// boot_uds.c
#include "boot_uds.h"
#include "uds_cfg.h"
#include "stm32f1xx_hal.h"

static uint8_t  s_ucBootSession 		= 0x01U;            // 0x01 默认会话，0x02 编程会话
static uint16_t s_usBootSeed 			= 0x1234U;          // 固定测试种子
static uint8_t  s_ucBootSeedRequested 	= 0U;           	// 是否已请求种子
static uint8_t 	s_ucSecurityLevel 		= 0U; 				// 0=未解锁, 1=已解锁一级
static uint8_t  s_ucBootFailedAttempts 	= 0U;          		// 密钥失败次数
static uint32_t s_ulBootLockoutTick 	= 0U;             	// 锁定起始时间戳

static uint8_t s_ucBootResetPending 	= 0U;				// 0x11 复位请求标志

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
 * @note    仅用于 Bootloader 阶段，支持 0x10、0x27、0x3E 等基础诊断服务，不依赖 App 层业务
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
        s_ucBootSession = subFunc;
		s_ucSecurityLevel = 0U;
		s_ucBootSeedRequested = 0U;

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
    return UDS_NRC_SERVICE_NOT_SUPPORTED;
}

uint8_t ucBootIsSecurityUnlocked(void)
{
    return s_ucSecurityLevel;
}
