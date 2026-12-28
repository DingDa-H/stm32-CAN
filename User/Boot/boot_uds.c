// boot_uds.c
#include "boot_uds.h"
#include "uds_cfg.h"
#include "stm32f1xx_hal.h"
#include "boot_flash.h"
#include "can_tp_mid.h"
#include "can_cfg.h"
#include "boot_crc.h"
#include <stdint.h>
#include "project.h"

static uint8_t  s_ucBootSession 		= 0x01U;            // 0x01 默认会话，0x02 编程会话
static uint16_t s_usBootSeed 			= 0x1234U;          // 固定测试种子
static uint8_t  s_ucBootSeedRequested 	= 0U;           	// 是否已请求种子
static uint8_t 	s_ucSecurityLevel 		= 0U; 				// 0=未解锁, 1=已解锁一级
static uint8_t  s_ucBootFailedAttempts 	= 0U;          		// 密钥失败次数
static uint32_t s_ulBootLockoutTick 	= 0U;             	// 锁定起始时间戳

static uint8_t s_ucBootResetPending 	= 0U;				// 0x11 复位请求标志


/**
 * @brief  Bootloader 程序下载状态枚举
 */
typedef enum
{
    emBootProgIdle = 0U,        							// 空闲状态，等待 0x34 请求开始下载
    emBootProgErased,            							// 已完成 Flash 擦除，等待接收数据块
    emBootProgDownloading,       							// 正在接收 0x36 数据块
    emBootProgDone               							// 全部数据接收写入完成
} emBootProgStateTdf;

static emBootProgStateTdf s_emBootProgState = emBootProgIdle;  	// 下载状态机状态
static uint32_t s_ulProgTargetAddr  = 0U;                      	// 下载目标 Flash 起始地址
static uint32_t s_ulProgTotalLen    = 0U;                      	// 本次程序总长度（来自 0x34）
static uint32_t s_ulProgReceivedLen = 0U;                      	// 已经接收并写入的字节累计长度
static uint8_t  s_ucProgExpectedSeq = 1U;                      	// 期望收到的 0x36 块序列号

/* 为后续 0x36 奇数长度缓存预留，本轮先定义并初始化 */
static uint8_t  s_ucProgTailData    = 0U;                     	// 半字写入缓存：上一轮遗留的单字节
static uint8_t  s_ucProgTailValid   = 0U;                     	// 遗留单字节是否有效标志,1有效

/**
 * @brief   Bootloader UDS 模块初始化
 * @note    上电时清空会话、种子请求、安全状态与失败计数
 * @note    将锁定时间戳设为已过期，避免上电前 10 秒被误判为锁定
 */
void vBootUdsInit(void)
{
    s_ucBootSession 			= 0x01U;
    s_usBootSeed 				= 0x1234U;
    s_ucBootSeedRequested 		= 0U;
    s_ucSecurityLevel  			= 0U;
    s_ucBootFailedAttempts 		= 0U;
    s_ulBootLockoutTick 		= HAL_GetTick() - UDS_SEC_LOCKOUT_DELAY_MS;
	s_ucBootResetPending 		= 0U;
	
	s_emBootProgState   		= emBootProgIdle;
	s_ulProgTargetAddr  		= 0U;
	s_ulProgTotalLen    		= 0U;
	s_ulProgReceivedLen 		= 0U;
	s_ucProgExpectedSeq 		= 1U;
	s_ucProgTailData    		= 0U;
	s_ucProgTailValid   		= 0U;
}

uint8_t ucBootIsResetRequested(void)
{
    return s_ucBootResetPending;
}

// 提供给 main 函数查询：是不是进了编程会话
uint8_t ucBootIsProgrammingRequested(void)
{
    return (s_ucBootSession == 0x02U) ? 1U : 0U;
}


/**
 * @brief   Bootloader 	 专属 UDS 服务分发处理函数
 * @param   ucSid        服务 ID (SID)
 * @param   pucReq       指向完整的诊断请求数据缓冲区
 * @param   usReqLen     请求数据的有效字节长度
 * @param   pucResp      指向响应数据输出缓冲区（用于填充肯定响应）
 * @param   pusRespLen   输入输出参数：入参为响应缓冲区最大容量，返回时更新为实际肯定响应长度
 * @retval  返回 UDS 否定响应码 (NRC)：0U 表示处理成功并生成肯定响应；非 0U 表示失败对应的 NRC 错误码
 * @note    仅用于 Bootloader 阶段，支持 0x10、0x27、0x3E 、0x31等基础诊断服务，不依赖 App 层业务
 */
uint8_t ucBootHandleUdsService(uint8_t ucSid, const uint8_t *pucReq, uint16_t usReqLen, uint8_t *pucResp, uint16_t *pusRespLen)
{
		// 实现 0x10 (会话控制)
    if (ucSid == UDS_SID_DIAG_SESSION)
    {
        // 1. 长度校验：必须 2 字节
        if (usReqLen != 2U) return UDS_NRC_INCORRECT_LENGTH;

        // 2. 提取子功能（屏蔽抑制位 0x80）
        uint8_t subFunc = pucReq[1] & 0x7FU;

        // 3. 子功能合法性校验：Bootloader 只允许 0x01 / 0x02
        if ((subFunc != 0x01U) && (subFunc != 0x02U))
        {
            return UDS_NRC_SUB_FUNC_NOT_SUPPORTED;
        }

        // 4. 响应容量校验（肯定响应需 6 字节）
        if (*pusRespLen < 6U) return UDS_NRC_RESPONSE_TOO_LONG;

        // 5. 所有校验通过后再改状态，防止容量不足导致状态半改
		
		// 会话切换，无论切到默认/编程会话，必须重置整套下载状态机
		// 防止：中途切会话，旧的s_emBootProgDownloading等状态残留，绕过0x31直接继续0x36
        s_ucBootSession = subFunc;
		s_ucSecurityLevel = 0U;
		s_ucBootSeedRequested = 0U;
		
		s_emBootProgState 	= emBootProgIdle;
		s_ulProgTargetAddr  = 0U;
		s_ulProgTotalLen    = 0U;
		s_ulProgReceivedLen = 0U;
		s_ucProgExpectedSeq = 1U;
		s_ucProgTailData    = 0U;
		s_ucProgTailValid   = 0U;


        // 6. 抑制肯定响应位：带 0x80 则只切会话、不回包
        if ((pucReq[1] & 0x80U) != 0U)
        {
            *pusRespLen = 0U;
            return 0U;
        }

        // 7. 组装肯定响应 50 <subFunc> 00 32 01 F4
        pucResp[0] = 0x50U;
        pucResp[1] = subFunc;
        pucResp[2] = (uint8_t)(UDS_P2_MS >> 8);
        pucResp[3] = (uint8_t)(UDS_P2_MS & 0xFFU);
        pucResp[4] = (uint8_t)((UDS_P2_STAR_MS / 10U) >> 8);
        pucResp[5] = (uint8_t)((UDS_P2_STAR_MS / 10U) & 0xFFU);

        *pusRespLen = 6U;
        return 0U;
    }
		// 0x27
	if(ucSid == UDS_SID_SECURITY_ACCESS)
	{
		// 1. 长度校验：必须是 >=2 字节 (SID + 子功能)
		if (usReqLen < 2U) return UDS_NRC_INCORRECT_LENGTH;
		
		if (*pusRespLen < 3U) return UDS_NRC_RESPONSE_TOO_LONG;
		
		// 2. 提取子功能	
		uint8_t ucSubFunc = pucReq[1] & 0x7FU; // 屏蔽抑制位	
		if(s_ucBootSession != 0x02U) return UDS_NRC_CONDITIONS_NOT_CORRECT;
		
		// 【作业 7】实现 0x27 (安全访问，假设固定种子 12 34)
		// 提示：必须检查 s_ucBootSession == 0x02U，否则回 NRC 0x22
		// 如果子功能是 0x01，回 67 01 12 34
		// 如果子功能是 0x02 且 key 是 12 34，回 67 02；否则回 7F 27 35
		
		switch (ucSubFunc)
		{
			case 0x01:
			{
				 //  检查锁定状态s_ulLockoutTimestamp
				if ( (HAL_GetTick() - s_ulBootLockoutTick) < UDS_SEC_LOCKOUT_DELAY_MS )
				{
					return UDS_NRC_REQUIRED_TIME_DELAY;
				}
				else
				{
					// 只有之前达到过最大尝试次数（说明是真实锁定后解禁），才清零
					// 如果没有达到最大次数，不能在这里清零，必须保留累计！
					if (s_ucBootFailedAttempts >= UDS_SEC_MAX_ATTEMPTS)
					{
						s_ucBootFailedAttempts = 0U;
					}
				}
				
				if (usReqLen != 2U)
				{
					return UDS_NRC_INCORRECT_LENGTH;
				}
				
				// 每次重新请求种子，强制回到锁定状态
				s_ucSecurityLevel = 0U;
				
				// 使用局部变量计算种子
	//          uint16_t usSeed = (uint16_t)(HAL_GetTick() & 0xFFFFU);
				uint16_t usSeed = 0x1234U;
				if(usSeed == 0U)
				{
					usSeed = 0x1234U;
				}
				// 必须将生成的种子存入中间件，供 0x02 比对使用
				s_usBootSeed = usSeed;
				//把 s_ucSeedRequested 置为 1
				s_ucBootSeedRequested = 1U;
				
				if (*pusRespLen < 4U) return UDS_NRC_RESPONSE_TOO_LONG;
				
				pucResp[0] = (uint8_t)(pucReq[0] + 0x40U);
				pucResp[1] = ucSubFunc;
				pucResp[2] = (uint8_t)(usSeed >> 8U);
				pucResp[3] = (uint8_t)(usSeed & 0xFFU);
				*pusRespLen = 4U;
				return 0U;
				
			}
			case 0x02:
			{
				if (usReqLen != 4U)
				{
					return UDS_NRC_INCORRECT_LENGTH;
				}
				
				// 发送密钥前，也必须检查是否处于锁定延时中
				if ((HAL_GetTick() - s_ulBootLockoutTick) < UDS_SEC_LOCKOUT_DELAY_MS)
				{
					return UDS_NRC_REQUIRED_TIME_DELAY;
				}
				
				if(s_ucBootSeedRequested == 0U)
				{
					return UDS_NRC_REQUEST_SEQUENCE_ERROR;
				}
				// 提取诊断仪发来的 Key
				uint16_t usKeyRecv = ((uint16_t)pucReq[2] << 8) | pucReq[3];
				// 提取种子，计算期望的 Key
				uint16_t usSeed = s_usBootSeed;
	//          uint16_t usKeyExpected = usSeed + 0x1111U;
				uint16_t usKeyExpected = usSeed;
				
				if(usKeyRecv == usKeyExpected)
				{
					// 校验成功：解锁、清除种子标志防重放
					s_ucSecurityLevel  = 1U;
					s_ucBootSeedRequested = 0U;
					
					//解锁成功后，必须把之前的失败次数清零
					s_ucBootFailedAttempts = 0U;
									
					// 返回肯定响应 67 02
					if (*pusRespLen >= 2U)
					{
						pucResp[0] = (uint8_t)(pucReq[0] + 0x40U);
						pucResp[1] = ucSubFunc;
						*pusRespLen = 2U;
						return 0U;
					}
					else
					{
						return UDS_NRC_RESPONSE_TOO_LONG;
					}
				}
				else
				{
					uint8_t failCount = s_ucBootFailedAttempts + 1U;
					s_ucBootFailedAttempts = failCount;
					
					if (failCount >= UDS_SEC_MAX_ATTEMPTS)
					{
						// 触发锁定
						s_ulBootLockoutTick = HAL_GetTick();
						// 锁定后，强制要求下次必须重新请求种子！
						s_ucBootSeedRequested = 0U;
						
						return UDS_NRC_EXCEED_NUM_OF_ATTEMPTS;
					}
					else
					{
						return UDS_NRC_INVALID_KEY;
					}
				}
			}
			default:
				//  不支持该子功能
				return UDS_NRC_SUB_FUNC_NOT_SUPPORTED;
		}
	}
	
		// 0x3E (心跳，原样回复)
    if(ucSid == UDS_SID_TESTER_PRESENT)
	{
		// 1. 长度校验：必须是 2 字节 (SID + 子功能)
		if (usReqLen != 2U) return UDS_NRC_INCORRECT_LENGTH;
		
		uint8_t subFunc = pucReq[1] & 0x7F;
		// 2. 子功能校验（0x3E 只支持 0x00）
		if (subFunc != 0x00U)
		{
			return UDS_NRC_SUB_FUNC_NOT_SUPPORTED;
		}
		// 4. 容量校验（防御性编程，千万不能漏）
		if (*pusRespLen < 2U)
		{
			return UDS_NRC_RESPONSE_TOO_LONG; // 空间太小，打包不了响应
		}
		// 抑制肯定响应位
        if ((pucReq[1] & 0x80U) != 0U)
        {
            *pusRespLen = 0U;
            return 0U;
        }
		pucResp[0] = (uint8_t)(pucReq[0] + 0x40U); // 0x3E + 0x40 = 0x7E
		pucResp[1] = pucReq[1];
		*pusRespLen = 2U;
		
		return 0U; // 0表示成功，让中间件去发送
	}
	
        // 0x11 ECUReset
    if (ucSid == UDS_SID_ECU_RESET)
    {
        // 1. 长度校验：必须是 2 字节 (SID + 子功能)
        if (usReqLen != 2U)
        {
            return UDS_NRC_INCORRECT_LENGTH;
        }

        // 2. 提取子功能（屏蔽抑制肯定响应位 0x80）
        uint8_t ucSubFunc = pucReq[1] & 0x7FU;

        // 3. 目前只支持 0x01 HardReset 硬复位
        if (ucSubFunc != 0x01U)
        {
            return UDS_NRC_SUB_FUNC_NOT_SUPPORTED;
        }

        // 4. 肯定响应需要 2 字节
        if (*pusRespLen < 2U)
        {
            return UDS_NRC_RESPONSE_TOO_LONG;
        }

        // 5. 置位复位请求标志，由主循环延迟执行复位
        s_ucBootResetPending = 1U;

        // 6. 如果请求带抑制位 0x80，只复位、不回肯定响应
        if ((pucReq[1] & 0x80U) != 0U)
        {
            *pusRespLen = 0U;
            return 0U;
        }

        // 7. 组装肯定响应 51 01
        pucResp[0] = 0x51U;
        pucResp[1] = 0x01U;
        *pusRespLen = 2U;
        return 0U;
    }
	
	    // 0x31 RoutineControl 擦除
    if (ucSid == UDS_SID_ROUTINE_CONTROL)
    {
        // 1. 长度校验：31 01 FF 00 共 4 字节
        if (usReqLen != 4U)
        {
            return UDS_NRC_INCORRECT_LENGTH;
        }

        // 2. 权限校验：必须在编程会话且已解锁
        if (s_ucBootSession != 0x02U)
        {
            return UDS_NRC_CONDITIONS_NOT_CORRECT;
        }
        if (ucBootIsSecurityUnlocked() != 1U)
        {
            return UDS_NRC_SECURITY_DENIED;
        }

        // 3. 子功能校验：只支持 0x01 StartRoutine
        if (pucReq[1] != 0x01U)
        {
            return UDS_NRC_SUB_FUNC_NOT_SUPPORTED;
        }

        // 4. RID 校验：只支持 FF 00 擦除例程
        if ((pucReq[2] != 0xFFU) || (pucReq[3] != 0x00U))
        {
            return UDS_NRC_REQUEST_OUT_OF_RANGE;
        }

        // 5. 响应缓冲区校验：肯定响应需要 4 字节
        if (*pusRespLen < 4U)
        {
            return UDS_NRC_RESPONSE_TOO_LONG;
        }

        // 6. 先发送 7F 31 78 响应挂起
        // 若返回非 0U，表示发送失败
        uint8_t aucPending[3] = {0x7FU, 0x31U, 0x78U};
		if(ucCanTpTransmit(CAN_ID_DIAG_RESP, aucPending, 3U) != 0U)
		{
			return UDS_NRC_GENERAL_PROGRAMMING_FAILURE;
		}
        // 7. 清理全部刷写状态
        s_emBootProgState 	= emBootProgIdle;
		s_ulProgTargetAddr  = 0U;                      	// 下载目标 Flash 起始地址
		s_ulProgTotalLen    = 0U;                      	// 本次程序总长度（来自 0x34）
		s_ulProgReceivedLen = 0U;                      	// 已经接收并写入的字节累计长度
		s_ucProgExpectedSeq = 1U;                      	// 期望收到的 0x36 块序列号

		s_ucProgTailData    = 0U;                     	// 半字写入缓存：上一轮遗留的单字节
		s_ucProgTailValid   = 0U;

        // 8. 解锁 Flash 并擦除元数据页 + App 区
        if(ucBootFlashUnlock() != 0U) return UDS_NRC_GENERAL_PROGRAMMING_FAILURE;

		// 元数据页擦除失败
		if(ucBootFlashErasePage(BOOT_META_ADDR) != 0U)
		{
			vBootFlashLock();
			return UDS_NRC_GENERAL_PROGRAMMING_FAILURE;
		}
		// 擦除App 区
		for (uint32_t ulAddr = BOOT_APP_BASE_ADDR; ulAddr <= BOOT_APP_END_ADDR; ulAddr += 0x400U)
		{
			if(ucBootFlashErasePage(ulAddr) != 0U)
			{
				vBootFlashLock();
				return UDS_NRC_GENERAL_PROGRAMMING_FAILURE;
			}
		}
		vBootFlashLock();								//上锁
        // 9. 擦除成功，状态切到 emBootProgErased
        s_emBootProgState = emBootProgErased;

        // 10. 组装肯定响应 71 01 FF 00
        pucResp[0] = 0x71U;
        pucResp[1] = 0x01U;
        pucResp[2] = 0xFFU;
        pucResp[3] = 0x00U;
        *pusRespLen = 4U;
        return 0U;
    }
	    // 0x34 RequestDownload	请求下载
    if (ucSid == UDS_SID_REQUEST_DOWNLOAD)
    {
        // 1. 长度校验：34 00 44 addr4 size4 共 11 字节
        if (usReqLen != 11U)
        {
            return UDS_NRC_INCORRECT_LENGTH;
        }

        // 2. 会话与安全校验
        if (s_ucBootSession != 0x02U)
        {
            return UDS_NRC_CONDITIONS_NOT_CORRECT;
        }
        if (ucBootIsSecurityUnlocked() != 1U)
        {
            return UDS_NRC_SECURITY_DENIED;
        }

        // 3. 必须已经完成 0x31 擦除
        if (s_emBootProgState != emBootProgErased)
        {
            return UDS_NRC_REQUEST_SEQUENCE_ERROR;
        }

        // 4. 0x34 报文第 2 字节`dataFormatIdentifier(DFI)`、第 3 字节addressAndLengthFormatIdentifier 校验
        if (pucReq[1] != 0x00U)
        {
            return UDS_NRC_REQUEST_OUT_OF_RANGE;
        }
        if (pucReq[2] != 0x44U)
        {
            return UDS_NRC_REQUEST_OUT_OF_RANGE;
        }

        // 5. 大端解析 4 字节地址和 4 字节长度
        // 按大端拼出 ulProgAddr 和 ulProgSize
		uint32_t ulProgAddr = ((uint32_t)pucReq[3] << 24) |
                      ((uint32_t)pucReq[4] << 16) |
                      ((uint32_t)pucReq[5] << 8)  |
                      ((uint32_t)pucReq[6]);

		uint32_t ulProgSize = ((uint32_t)pucReq[7] << 24) |
                      ((uint32_t)pucReq[8] << 16) |
                      ((uint32_t)pucReq[9] << 8)  |
                      ((uint32_t)pucReq[10]);

        // 6. 地址与长度范围校验
        if(ulProgAddr != BOOT_APP_BASE_ADDR) return UDS_NRC_REQUEST_OUT_OF_RANGE;;
		
		if ((ulProgSize == 0U) || (ulProgSize > BOOT_APP_SIZE))
		{
			return UDS_NRC_REQUEST_OUT_OF_RANGE;
		}

        // 7. 响应缓冲区校验：肯定响应需要 4 字节
        if (*pusRespLen < 4U)
        {
            return UDS_NRC_RESPONSE_TOO_LONG;
        }

        // 8. 保存下载状态
        // 设置目标地址、总长度；
        s_ulProgTargetAddr  = ulProgAddr;
		s_ulProgTotalLen    = ulProgSize;
		
		// 清空已接收长度、期望序列号置 1、清空尾字节缓存；
		s_ulProgReceivedLen = 0U;
		s_ucProgExpectedSeq = 1U;
		s_ucProgTailData    = 0U;
		s_ucProgTailValid	= 0U;
		// 状态切到 emBootProgDownloading (正在接收 0x36 数据块
		s_emBootProgState = emBootProgDownloading;
        // 9. 肯定响应 74 20 00 40
        pucResp[0] = 0x74U;
        pucResp[1] = 0x20U;
        pucResp[2] = 0x00U;
        pucResp[3] = 0x40U;
        *pusRespLen = 4U;
        return 0U;
    }
	    // 0x36 TransferData
    if (ucSid == UDS_SID_TRANSFER_DATA)
    {
        // 1. 长度校验：SID + 序列号 + 至少 1 字节数据
        if (usReqLen < 3U)
        {
            return UDS_NRC_INCORRECT_LENGTH;
        }

        // 2. 会话、安全、状态校验
        // 补充：编程会话、安全解锁、emBootProgDownloading 三项检查
        if (s_ucBootSession != 0x02U) return UDS_NRC_CONDITIONS_NOT_CORRECT;
        if (ucBootIsSecurityUnlocked() != 1U) return UDS_NRC_SECURITY_DENIED;
        if (s_emBootProgState != emBootProgDownloading) return UDS_NRC_REQUEST_SEQUENCE_ERROR;
        
        // 3. 序列号校验
        if(pucReq[1] != s_ucProgExpectedSeq) return UDS_NRC_WRONG_BLOCK_SEQUENCE_COUNTER;

        const uint8_t *pucData = &pucReq[2];					//指针指向实际数据的开头
        uint16_t usDataLen = (uint16_t)(usReqLen - 2U);			//-2 减去的是SID 和序列号

        // 4. 长度边界校验
        if((s_ulProgReceivedLen + usDataLen)> s_ulProgTotalLen) return UDS_NRC_REQUEST_OUT_OF_RANGE;

        // 5. 响应缓冲区校验：肯定响应需 2 字节
        if (*pusRespLen < 2U)
        {
            return UDS_NRC_RESPONSE_TOO_LONG;
        }

        // 6. 解锁 Flash
        if (ucBootFlashUnlock() != 0U)
        {
            return UDS_NRC_GENERAL_PROGRAMMING_FAILURE;
        }

        uint8_t ucWriteFailed = 0U;

        // 7. 处理上一包遗留的奇数尾字节
        if (s_ucProgTailValid == 1U)
        {
            uint16_t a = (uint16_t) pucData[0]<< 8U | (uint16_t)s_ucProgTailData;
			if(ucBootFlashWriteHalfWord(s_ulProgTargetAddr + s_ulProgReceivedLen - 1U,a) == 0U)
			{
				s_ulProgReceivedLen++;
				pucData++;										//指针指向下一个位置
				usDataLen--;
				s_ucProgTailValid = 0U;
			}else ucWriteFailed = 1U;
        }

        // 8. 写入剩余偶数长度数据
        if (ucWriteFailed == 0U)
        {
			// 最低一位强制清 0
			uint16_t usEvenLen = usDataLen & 0xFFFEU;
            if(usEvenLen > 0U)
			{
				// 0表示成功
				if(ucBootFlashWriteBuffer(s_ulProgTargetAddr + s_ulProgReceivedLen, pucData, usEvenLen) == 0U)
				{
					s_ulProgReceivedLen += usEvenLen;
					pucData += usEvenLen;						//指针未写入的位置
					usDataLen -= usEvenLen;
				}else ucWriteFailed = 1U;
			}
        }

        // 9. 当前包剩余 1 个字节时缓存
        if ((ucWriteFailed == 0U) && (usDataLen == 1U))
        {
            // 补充：保存尾字节，置有效标志，s_ulProgReceivedLen++
			s_ucProgTailData = pucData[0];
			s_ucProgTailValid = 1U;
            s_ulProgReceivedLen++;
        }

        // 10. 上锁 Flash
        vBootFlashLock();

        // 11. 失败处理
        if (ucWriteFailed != 0U)
        {
            s_emBootProgState = emBootProgIdle;
			return UDS_NRC_GENERAL_PROGRAMMING_FAILURE;
        }

        // 12. 序列号递增
        // 补充：s_ucProgExpectedSeq 加 1；uint8_t 从 0xFF 自然回绕到 0x00
		if(s_ucProgExpectedSeq == 0xFF)
		{
			s_ucProgExpectedSeq = 0x00;
		}else  s_ucProgExpectedSeq ++;
       

        // 13. 肯定响应 76
        pucResp[0] = 0x76U;
        pucResp[1] = pucReq[1];
        *pusRespLen = 2U;
        return 0U;
    }
		// 0x37 RequestTransferExit 请求退出下载
	if (ucSid == UDS_SID_REQUEST_TRANSFER_EXIT)
    {
        /* 校验请求报文长度*/
		if (usReqLen != 1U) return UDS_NRC_INCORRECT_LENGTH;
			  
		/* 校验当前诊断会话为编程会话(0x02)*/
		if (s_ucBootSession != 0x02U) return UDS_NRC_CONDITIONS_NOT_CORRECT;

		/* 校验安全访问已解锁，未解锁返回安全拒绝 */
		if (ucBootIsSecurityUnlocked() != 1U) return UDS_NRC_SECURITY_DENIED;

		/* 校验当前处于下载中状态，状态不对返回请求顺序错误 */
		if (s_emBootProgState != emBootProgDownloading)
		{
			return UDS_NRC_REQUEST_SEQUENCE_ERROR;
		}

		/* 校验已接收数据长度等于总下载长度，数据没收完返回请求顺序错误 */
		if (s_ulProgReceivedLen != s_ulProgTotalLen)
		{
			return UDS_NRC_REQUEST_SEQUENCE_ERROR;
		}

		/* 校验响应缓冲区长度 */
		if (*pusRespLen < 1U)
		{
			return UDS_NRC_RESPONSE_TOO_LONG;
		}

        // 先发送 7F 37 78 响应挂起，若返回非 0U，表示发送失败返回 0x72
        uint8_t aucPending[3] = {0x7FU, 0x37U, 0x78U};
		if(ucCanTpTransmit(CAN_ID_DIAG_RESP, aucPending, 3U) != 0U)
		{
			return UDS_NRC_GENERAL_PROGRAMMING_FAILURE;		// 通用编程失败
		}

        if (s_ucProgTailValid == 1U)
        {
			// 返回非0表示解锁失败
            if (ucBootFlashUnlock() != 0U)
            {
				s_emBootProgState = emBootProgIdle;
				s_ucProgTailValid = 0U;

                return UDS_NRC_GENERAL_PROGRAMMING_FAILURE;
            }
			// 奇数尾字节半字拼接
            uint16_t usHalfWord = (uint16_t)s_ucProgTailData | 0xFF00U;
			// 返回非0表示解锁失败
            if (ucBootFlashWriteHalfWord(s_ulProgTargetAddr + s_ulProgReceivedLen - 1U,
                                         usHalfWord) != 0U)
            {
				s_emBootProgState = emBootProgIdle;
				s_ucProgTailValid = 0U;

				// 上锁
                vBootFlashLock();
                return UDS_NRC_GENERAL_PROGRAMMING_FAILURE;
            }

            vBootFlashLock();
            s_ucProgTailValid = 0U;				// 置遗留半字无效标志（遗留半字已经处理过了）
        }
		// 对 s_ulProgTargetAddr 起 s_ulProgTotalLen 字节计算 CRC32
        uint32_t ulCrc = ulBootCrc32((const uint8_t *)(uintptr_t)s_ulProgTargetAddr,s_ulProgTotalLen);

		// 定义一个元数据结构体变量
		stBootMetaTdf stMeta = {0};

		stMeta.ulMagic   = BOOT_MAGIC;  		// 魔数，用来标记这块元数据是合法有效的，Boot 上电先校验这个
		stMeta.ulAppLen  = s_ulProgTotalLen; 	// 保存 App 固件总长度（本次下载的总字节数）
		stMeta.ulCrc32   = ulCrc;        		// 保存刚才算出来的固件 CRC32 校验值
		stMeta.ulVersion = 1U;           		// 固件版本号，这里固定写版本 1

        if (ucBootFlashUnlock() != 0U)
		{
			s_emBootProgState = emBootProgIdle;
			s_ucProgTailValid = 0U;
			return UDS_NRC_GENERAL_PROGRAMMING_FAILURE;
		}			
		// 先擦除元数据页再进行写入
        if (ucBootFlashErasePage(BOOT_META_ADDR) != 0U)
        {
			// 失败
			s_emBootProgState = emBootProgIdle;
			s_ucProgTailValid = 0U;

            vBootFlashLock();
            return UDS_NRC_GENERAL_PROGRAMMING_FAILURE;
        }

        if (ucBootFlashWriteBuffer(BOOT_META_ADDR,
                                   (const uint8_t *)&stMeta,
                                   (uint16_t)sizeof(stMeta)) != 0U)
        {
			s_emBootProgState = emBootProgIdle;
            vBootFlashLock();
            return UDS_NRC_GENERAL_PROGRAMMING_FAILURE;
        }
			
        vBootFlashLock();
		// 变更状态、发送响应
        s_emBootProgState = emBootProgDone;

        pucResp[0] = 0x77U;
        *pusRespLen = 1U;
        return 0U;
    }
	
    return UDS_NRC_SERVICE_NOT_SUPPORTED;
}

uint8_t ucBootIsSecurityUnlocked(void)
{
    return s_ucSecurityLevel;
}
