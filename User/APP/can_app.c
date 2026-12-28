#include "can_app.h"
#include "can_device.h"
#include "can_test.h"
#include "tim_device.h"
#include "button_mid.h"
#include "oled_device.h"
#include "project.h"             							// 为了 CAN_TEST_PROFILE 等宏
#include "stm32f1xx_hal.h"
#include <stdio.h>
#include "adc_device.h"
#include "can_timeout_mid.h"
#include "can_tp_mid.h"
#include "uds_mid.h"
#include "uds_cfg.h"
#include "test_app_bin.h"
#include "main.h"
/* ============ 发送板刷写状态机配置 ============ */
#if (CAN_NODE_ROLE == CAN_NODE_SENDER)
#define UPG_RESP_TIMEOUT_MS             1000U   			/* 普通 UDS 响应超时时间 */
#define UPG_TX_RETRY_TIMEOUT_MS         500U    			/* ISO-TP 发送失败重试超时时间 */
#define UPG_AFTER_77_DELAY_MS           100U    			/* 收到 0x77 后等待响应发送完成 */
#define UPG_NRC_TIMEOUT                 0xF0U   			/* 本地显示用错误码：等待响应超时，不是 UDS NRC */
#define UPG_NRC_TX_FAIL                 0xF1U   			/* 本地显示用错误码：ISO-TP 发送失败，不是 UDS NRC */

static uint8_t s_ucUpgNrc;          						/* 最近一次收到的否定响应码 NRC */
static uint8_t s_ucUpgNrcSid;       						/* 最近一次否定响应对应的请求 SID */
static uint32_t s_ulUpgErrorTick;							// 用于记录时间，方便显示计时，停留一段时间后自动返回
static uint8_t s_ucUpgErrorDrawn;    						/* 错误提示是否已经绘制，避免循环清除刷新造成闪烁 */

static emUpgradeStateTdf s_emUpgState;       				//当前状态
static uint32_t s_ulUpgTick;                 				//状态进入时的时间戳，用于超时判断
static uint32_t s_ulUpgRespTimeoutMs;        				//当前响应超时时间：普通响应 1000ms，收到 0x78 后切到 P2*
static uint32_t s_ulUpgOffset;               				//记录现在已经发到固件的第几个字节了
static uint8_t s_ucUpgBlockSeq;              				//0x36块序列号
static uint8_t ucUpgradeStartReq = 0;		 				// 0表示未触发，1表示按钮按下
static uint32_t s_ulUpgBinLen;								// 发送板状态机内部使用的本次刷写总长度
#endif


// 业务层发送缓存（与测试层隔离开）：三类发送帧各用独立缓冲，Tim/Tri/Req 各自递增、互不影响
static uint8_t s_aucAppTxData_Timing[8]  = {0x11, 0x22, 0x33, 0x44};
static uint8_t s_aucAppTxData_Trigger[8] = {0x11, 0x22, 0x33, 0x44};
static uint8_t s_aucAppTxData_Request[8] = {0x11, 0x22, 0x33, 0x44};

// 接收诊断报文的数据
uint8_t aucDiagBuf[64];
// 接收诊断报文的总长度
uint16_t usDiagLen = 0U;

// 触发发送标志位
static uint8_t s_ucTriggerFlag;
// 请求发送标志位
static uint8_t s_ucRequestFlag;

// 定时发送帧数据
static stCanTxParamTdf stTxMsg_Timing =
{
	.ulID    = CAN_ID_TIMING_MSG,
	.ucDLC   = 4,
	.pucData = s_aucAppTxData_Timing,
	.ulIDE   = CAN_ID_EXT,
	.ulRTR   = CAN_RTR_DATA,
};

// 触发发送帧数据
static stCanTxParamTdf stTxMsg_Trigger =
{
	.ulID    = 0x555,
	.ucDLC   = 4,
	.pucData = s_aucAppTxData_Trigger,
	.ulIDE   = CAN_ID_STD,
	.ulRTR   = CAN_RTR_DATA,
};

// 请求数据帧（请求方自身为 0x777 数据帧，仅作触发信号，对齐江协原版 0x3FF 的做法）
static stCanTxParamTdf stTxMsg_Request =
{
	.ulID    = 0x777,
	.ucDLC   = 0,
	.pucData = s_aucAppTxData_Request,
	.ulIDE   = CAN_ID_STD,
	.ulRTR   = CAN_RTR_DATA,
};

// 请求遥控帧（0x789 标准遥控帧，对齐江协原版 0x300 遥控帧请求的做法，无数据场）
static stCanTxParamTdf stTxMsg_Request_REMOTE =
{
	.ulID    = 0x789,
	.ucDLC   = 0,
	.pucData = s_aucAppTxData_Request,
	.ulIDE   = CAN_ID_STD,
	.ulRTR   = CAN_RTR_REMOTE,
};

// 请求发送帧数据（数据）
static stCanTxParamTdf stTxMsg_Request_DATA =
{
	.ulID    = 0x666,
	.ucDLC   = 4,
	.pucData = s_aucAppTxData_Request,
	.ulIDE   = CAN_ID_STD,
	.ulRTR   = CAN_RTR_DATA,
};

// ADC 周期上报帧：Data[0..1]=12 位码值（小端），Data[2]=帧序号
static uint8_t s_aucAppTxData_Adc[8];
static stCanTxParamTdf stTxMsg_Adc =
{
	.ulID    = CAN_ID_ADC_MSG,
	.ucDLC   = 3,
	.pucData = s_aucAppTxData_Adc,
	.ulIDE   = CAN_ID_STD,
	.ulRTR   = CAN_RTR_DATA,
};

/**
 * @brief   CAN 应用层初始化
 * @note    根据 project.h 中的宏配置，计算滤波参数并调用底层初始化
 */
// can_app.c 中修改 vCanAppInit 函数
// can_app.c
void vCanAppInit(void)
{
    CAN_FilterTypeDef stFilter = {0};
    
    // 通用配置
    stFilter.FilterBank = 0;
    stFilter.FilterActivation = ENABLE;
    stFilter.FilterFIFOAssignment = CAN_FILTER_FIFO0;

#if (CAN_TEST_PROFILE == CAN_TEST_ALL_PASS)
    stFilter.FilterIdHigh = 0;
    stFilter.FilterIdLow = 0;
    stFilter.FilterMaskIdHigh = 0;
    stFilter.FilterMaskIdLow = 0;
    stFilter.FilterMode = CAN_FILTERMODE_IDMASK;
    stFilter.FilterScale = CAN_FILTERSCALE_32BIT;

#elif (CAN_TEST_PROFILE == CAN_TEST_16BIT_MASK)
    stFilter.FilterIdHigh = 0x200 << 5;
    stFilter.FilterIdLow = 0x320 << 5;
    stFilter.FilterMaskIdHigh = (0x700 << 5) | 0x10 | 0x08;
    stFilter.FilterMaskIdLow = (0x7F0 << 5) | 0x10 | 0x08;
    stFilter.FilterMode = CAN_FILTERMODE_IDMASK;
    stFilter.FilterScale = CAN_FILTERSCALE_16BIT;

#elif (CAN_TEST_PROFILE == CAN_TEST_16BIT_LIST)
    stFilter.FilterIdHigh = 0x234 << 5;
    stFilter.FilterIdLow = 0x345 << 5;
    stFilter.FilterMaskIdHigh = 0x567 << 5;
    stFilter.FilterMaskIdLow = 0x000 << 5;
    stFilter.FilterMode = CAN_FILTERMODE_IDLIST;
    stFilter.FilterScale = CAN_FILTERSCALE_16BIT;

#elif (CAN_TEST_PROFILE == CAN_TEST_32BIT_MASK)
    // 在常量后加 u，并先把常量强转为 uint32_t，再做移位
    uint32_t ulId = ((uint32_t)0x12345600u << 3) | 0x4;
    
    // 加上 0x4 掩码位，严格限制“必须是扩展帧” + “必须是数据帧”
    uint32_t ulMask = ((uint32_t)0x1FFFFF00u << 3) | 0x4 | 0x2; 
    
    stFilter.FilterIdHigh = ulId >> 16;
    stFilter.FilterIdLow  = ulId & 0xFFFF;
    stFilter.FilterMaskIdHigh = ulMask >> 16;
    stFilter.FilterMaskIdLow  = ulMask & 0xFFFF;
    stFilter.FilterMode = CAN_FILTERMODE_IDMASK;
    stFilter.FilterScale = CAN_FILTERSCALE_32BIT;

#else /* CAN_TEST_PROFILE == CAN_TEST_32BIT_LIST */
    // 这里同样要防止溢出警告
    uint32_t ulId1 = ((uint32_t)0x123u << 21);
    uint32_t ulId2 = ((uint32_t)0x12345678u << 3) | 0x4;
    
    stFilter.FilterIdHigh = ulId1 >> 16;
    stFilter.FilterIdLow  = ulId1 & 0xFFFF;
    stFilter.FilterMaskIdHigh = ulId2 >> 16;
    stFilter.FilterMaskIdLow  = ulId2 & 0xFFFF;
    stFilter.FilterMode = CAN_FILTERMODE_IDLIST;
    stFilter.FilterScale = CAN_FILTERSCALE_32BIT;
#endif
	//初始化需要监控的报文列表
	vCanTimeoutInit();
	
	//系统上电先清空一次 ISO-TP 状态
	vCanTpInit();		
	vUdsInit(); 
	
	// =========================================================
    // 填充 Bank 1 结构体：专门放行诊断 ID (0x7E0 和 0x7E8)
    // =========================================================
    CAN_FilterTypeDef stDiagFilter = {0};
    
    stDiagFilter.FilterBank = 1;                          
    stDiagFilter.FilterMode = CAN_FILTERMODE_IDLIST;      
    stDiagFilter.FilterScale = CAN_FILTERSCALE_16BIT;     
    stDiagFilter.FilterFIFOAssignment = CAN_FILTER_FIFO0; 
    stDiagFilter.FilterActivation = ENABLE;               

    stDiagFilter.FilterIdHigh = (CAN_ID_DIAG_REQ << 5) & 0xFFFF;
    stDiagFilter.FilterIdLow  = (CAN_ID_DIAG_RESP << 5) & 0xFFFF;
    stDiagFilter.FilterMaskIdHigh = 0;
    stDiagFilter.FilterMaskIdLow  = 0;

    // =========================================================
    // 统一交给底层配置并启动
    // =========================================================
    // 配置 Bank 0
    if (vCanDeviceConfigFilter(&stFilter) != 0U)
    {
        Error_Handler();
    }
    // 配置 Bank 1
    if (vCanDeviceConfigFilter(&stDiagFilter) != 0U)
    {
        Error_Handler();
    }
    // 启动 CAN 外设
    if (vCanDeviceStart() != 0U)
    {
        Error_Handler();
    }
}

#if (CAN_NODE_ROLE == CAN_NODE_SENDER)
/**
 * @brief   切换升级状态并刷新状态时间戳
 */
static void vUpgGotoState(emUpgradeStateTdf emNextState)
{
    s_emUpgState = emNextState;
    s_ulUpgTick = HAL_GetTick();
    s_ulUpgRespTimeoutMs = UPG_RESP_TIMEOUT_MS;
}

/**
 * @brief   进入升级错误状态并记录错误码、SID 和错误时间戳
 */
static void vUpgEnterError(uint8_t ucSid, uint8_t ucNrc)
{
    s_ucUpgNrcSid = ucSid;
    s_ucUpgNrc = ucNrc;
    s_ulUpgErrorTick = HAL_GetTick();
    s_ucUpgErrorDrawn = 0U;
    s_emUpgState = UPG_ERROR;
}

/**
 * @brief   尝试发送升级请求，发送成功则切换到下一状态
 * @retval  1：发送成功；0：发送失败或已进入错误状态
 */
static uint8_t ucUpgTrySend(uint8_t ucSid,
                            const uint8_t *pucData,
                            uint16_t usLen,
                            emUpgradeStateTdf emNextState)
{
    if (ucCanTpTransmit(CAN_ID_DIAG_REQ, pucData, usLen) == 0U)
    {
        vUpgGotoState(emNextState);
        return 1U;
    }

    if ((HAL_GetTick() - s_ulUpgTick) >= UPG_TX_RETRY_TIMEOUT_MS)
    {
        vUpgEnterError(ucSid, UPG_NRC_TX_FAIL);
    }
    return 0U;
}

/**
 * @brief   检查等待响应是否超时，超时则进入错误状态
 * @retval  1：已超时；0：未超时
 */
static uint8_t ucUpgCheckRespTimeout(uint8_t ucSid)
{
    if ((HAL_GetTick() - s_ulUpgTick) >= s_ulUpgRespTimeoutMs)
    {
        vUpgEnterError(ucSid, UPG_NRC_TIMEOUT);
        return 1U;
    }
    return 0U;
}

/**
 * @brief   处理 7F 否定响应；0x78 响应挂起时重新计时
 * @retval  1：已处理否定响应；0：不是对应 SID 的否定响应
 */
static uint8_t ucUpgHandleNrc(uint8_t ucExpectedSid)
{
    if ((usDiagLen >= 3U) &&
        (aucDiagBuf[0] == 0x7FU) &&
        (aucDiagBuf[1] == ucExpectedSid))
    {
        if (aucDiagBuf[2] == 0x78U)
        {
            // 收到响应挂起后使用 P2*（UDS_P2_STAR_MS）继续等待，避免 0x31 擦除超过 1 秒误判超时
            s_ulUpgRespTimeoutMs = UDS_P2_STAR_MS;
            s_ulUpgTick = HAL_GetTick();
        }
        else
        {
            vUpgEnterError(aucDiagBuf[1], aucDiagBuf[2]);
        }
        return 1U;
    }
    return 0U;
}

/**
 * @brief   组装 0x34 RequestDownload 请求报文
 * @retval  请求报文长度（11 字节）
 */
static uint16_t usUpgBuildRequestDownload(uint8_t *pucBuf, uint32_t ulAddr, uint32_t ulLen)
{
    pucBuf[0]  = 0x34U;
    pucBuf[1]  = 0x00U;
    pucBuf[2]  = 0x44U;

    pucBuf[3]  = (uint8_t)((ulAddr >> 24) & 0xFFU);
    pucBuf[4]  = (uint8_t)((ulAddr >> 16) & 0xFFU);
    pucBuf[5]  = (uint8_t)((ulAddr >> 8)  & 0xFFU);
    pucBuf[6]  = (uint8_t)( ulAddr        & 0xFFU);

    pucBuf[7]  = (uint8_t)((ulLen >> 24) & 0xFFU);
    pucBuf[8]  = (uint8_t)((ulLen >> 16) & 0xFFU);
    pucBuf[9]  = (uint8_t)((ulLen >> 8)  & 0xFFU);
    pucBuf[10] = (uint8_t)( ulLen        & 0xFFU);

    return 11U;
}

/**
 * @brief   计算当前 0x36 块可发送的数据长度
 * @retval  本块数据长度，最多 CAN_TP_RX_BUF_SIZE - 2 字节
 * @note    剩余长度按 s_ulUpgBinLen - s_ulUpgOffset 计算；
 *          SID 和块序列计数器各占 1 字节，不包含在数据长度内
 */
static uint16_t usUpgGetBlockDataLen(void)
{
    uint32_t ulRemain;
    uint16_t usMaxDataLen = (uint16_t)(CAN_TP_RX_BUF_SIZE - 2U);

    if (s_ulUpgOffset >= s_ulUpgBinLen)
    {
        return 0U;
    }

    ulRemain = s_ulUpgBinLen - s_ulUpgOffset;
    if (ulRemain > (uint32_t)usMaxDataLen)
    {
        return usMaxDataLen;
    }
    return (uint16_t)ulRemain;
}

/**
 * @brief   周期跑的自动升级状态机任务函数
 */
void vSenderUpgradeTask(void)
{
	
    switch(s_emUpgState)
	{
		case UPG_IDLE:
		{
			// 判断按键是否被按下，按下进入
			if(ucUpgradeStartReq != 0) 
			{
				ucUpgradeStartReq = 0U; 			//清除标志
				s_ucUpgNrc = 0U;
				s_ucUpgNrcSid = 0U;
				s_ulUpgErrorTick = 0U;
				vUpgGotoState(UPG_SEND_10_02);
				
				s_ulUpgOffset = 0U;
				s_ucUpgBlockSeq = 1U;
				s_ulUpgBinLen = s_ulTestAppBinLen;
			}
			break;
		}
		case UPG_SEND_10_02:
		{
			static const uint8_t aucData[] = {0x10U, 0x02U};
			// 发送对应的UDS以及做发送失败后的重试的时间判断
			(void)ucUpgTrySend(UDS_SID_DIAG_SESSION, aucData, (uint16_t)sizeof(aucData), UPG_WAIT_50);
			break;
		}
		case UPG_WAIT_50:
		{
			// 检查等待响应是否超时
			if (ucUpgCheckRespTimeout(UDS_SID_DIAG_SESSION) != 0U)
			{
				break;
			}
			// 没超时，尝试从 ISO-TP 取数据
			if(ucCanTpGetMessage(aucDiagBuf,sizeof(aucDiagBuf),&usDiagLen) == 1U)
			{
				// 处理 7F 否定响应，1 ：已处理否定响应
				if (ucUpgHandleNrc(UDS_SID_DIAG_SESSION) == 0U)
				{
					//成功取得,判断收到50 02肯定响应
					if ((usDiagLen >= 2U) && (aucDiagBuf[0] == 0x50U) &&
							 (aucDiagBuf[1] == 0x02U))
					{
						vUpgGotoState(UPG_SEND_27_01);
					}
				}
			}
			break;
		}
		case UPG_SEND_27_01:
		{
			static const uint8_t aucData[] = {0x27U, 0x01U};
			(void)ucUpgTrySend(UDS_SID_SECURITY_ACCESS, aucData, (uint16_t)sizeof(aucData), UPG_WAIT_6701);
			break;
		}
		case UPG_WAIT_6701:
		{
			// 发送对应的UDS以及做发送失败后的重试的时间判断
			if (ucUpgCheckRespTimeout(UDS_SID_SECURITY_ACCESS) != 0U)
			{
				break;
			}
			// 尝试从 ISO-TP 取数据
			if(ucCanTpGetMessage(aucDiagBuf,sizeof(aucDiagBuf),&usDiagLen) == 1U)
			{
				// 处理 7F 否定响应，1 ：已处理否定响应
				if (ucUpgHandleNrc(UDS_SID_SECURITY_ACCESS) == 0U)
				{
					//成功取得,判断收到67 01 + 2字节种子肯定响应
					if ((usDiagLen >= 4U) && (aucDiagBuf[0] == 0x67U) && (aucDiagBuf[1] == 0x01U))
					{
						vUpgGotoState(UPG_SEND_27_02);
					}
				}
			}
			break;
		}
		case UPG_SEND_27_02:
		{
			static const uint8_t aucData[] = {0x27U, 0x02U, 0x12U, 0x34U};
			// 发送对应的UDS以及做发送失败后的重试的时间判断
			(void)ucUpgTrySend(UDS_SID_SECURITY_ACCESS, aucData, (uint16_t)sizeof(aucData), UPG_WAIT_6702);
			break;
		}
		case UPG_WAIT_6702:
		{
			// 检查等待响应是否超时
			if (ucUpgCheckRespTimeout(UDS_SID_SECURITY_ACCESS) != 0U)
			{
				break;
			}
			// 尝试从 ISO-TP 取数据
			if(ucCanTpGetMessage(aucDiagBuf,sizeof(aucDiagBuf),&usDiagLen) == 1U)
			{
				// 处理 7F 否定响应，1 ：已处理否定响应
				if (ucUpgHandleNrc(UDS_SID_SECURITY_ACCESS) == 0U)
				{
					//成功取得,判断收到67 02肯定响应
					if ((usDiagLen >= 2U) && (aucDiagBuf[0] == 0x67U) && (aucDiagBuf[1] == 0x02U))
					{
						vUpgGotoState(UPG_SEND_31);
					}
				}
			}
			break;
		}
		case UPG_SEND_31:
		{
			static const uint8_t aucData[] = {0x31U, 0x01U, 0xFFU, 0x00U};
			// 发送对应的UDS以及做发送失败后的重试的时间判断
			(void)ucUpgTrySend(UDS_SID_ROUTINE_CONTROL, aucData, (uint16_t)sizeof(aucData), UPG_WAIT_71);
			break;
		}
		case UPG_WAIT_71:
		{
			// 检查等待响应是否超时
			if (ucUpgCheckRespTimeout(UDS_SID_ROUTINE_CONTROL) != 0U)
			{
				break;
			}
			// 尝试从 ISO-TP 取数据
			if(ucCanTpGetMessage(aucDiagBuf,sizeof(aucDiagBuf),&usDiagLen) == 1U)
			{
				// 处理 7F 否定响应，1 ：已处理否定响应
				if (ucUpgHandleNrc(UDS_SID_ROUTINE_CONTROL) == 0U)
				{
					//成功取得,判断收到71 01 FF 00肯定响应
					if ((usDiagLen >= 4U) &&
						(aucDiagBuf[0] == 0x71U) &&
						(aucDiagBuf[1] == 0x01U) &&
						(aucDiagBuf[2] == 0xFFU) &&
						(aucDiagBuf[3] == 0x00U))
					{
						vUpgGotoState(UPG_SEND_34);
					}
				}
			}
			break;
		}
		case UPG_SEND_34:
		{
			uint8_t aucData[11];
			// 组装 0x34 RequestDownload 请求报文
			uint16_t usDataLen = usUpgBuildRequestDownload(aucData, BOOT_APP_BASE_ADDR, s_ulUpgBinLen);
			// // 发送对应的UDS以及做发送失败后的重试的时间判断
			(void)ucUpgTrySend(UDS_SID_REQUEST_DOWNLOAD, aucData, usDataLen, UPG_WAIT_74);
			break;
		}
		case UPG_WAIT_74:
		{
			// 检查等待响应是否超时
			if (ucUpgCheckRespTimeout(UDS_SID_REQUEST_DOWNLOAD) != 0U)
			{
				break;
			}
			// 尝试从 ISO-TP 取数据
			if(ucCanTpGetMessage(aucDiagBuf,sizeof(aucDiagBuf),&usDiagLen) == 1U)
			{
				// 处理 7F 否定响应，1 ：已处理否定响应
				if (ucUpgHandleNrc(UDS_SID_REQUEST_DOWNLOAD) == 0U)
				{
					//成功取得,判断收到74 20 00 40肯定响应
					if ((usDiagLen >= 4U) &&
						(aucDiagBuf[0] == 0x74U) &&
						(aucDiagBuf[1] == 0x20U) &&
						(aucDiagBuf[2] == 0x00U) &&
						(aucDiagBuf[3] == 0x40U))
					{
						vUpgGotoState(UPG_SEND_36);
					}
				}
			}
			break;
		}
		case UPG_SEND_36:
		{
			// 根据当前取数据的位置，从镜像中取出一块数据，组装成 0x36 请求并发送
			uint8_t aucData[CAN_TP_RX_BUF_SIZE];	// 用于组装 0x36 请求
			uint16_t usDataLen;					// 本块数据长度

			// 防御检查：已经没有剩余数据时，不发送 0x36
			if (s_ulUpgOffset >= s_ulUpgBinLen)
			{
				vUpgGotoState(UPG_SEND_37);
				break;
			}

			// 1. 计算本块实际要发送的数据长度，最多 62 字节
			usDataLen = usUpgGetBlockDataLen();
			if (usDataLen == 0U)
			{
				vUpgGotoState(UPG_SEND_37);
				break;
			}

			// 2. 组装 0x36 请求：SID + 块序列号 + 数据
			aucData[0] = UDS_SID_TRANSFER_DATA;  // 0x36
			aucData[1] = s_ucUpgBlockSeq;

			// 3. 从 s_TestAppBin + s_ulUpgOffset 取数据
			for (uint16_t i = 0U; i < usDataLen; i++)
			{
				aucData[2U + i] = s_TestAppBin[s_ulUpgOffset + i];
			}

			// 4. 发送并进入等待 0x76 响应状态
			(void)ucUpgTrySend(UDS_SID_TRANSFER_DATA,
							   aucData,
							   (uint16_t)(usDataLen + 2U),
							   UPG_WAIT_76);
			break;
		}
		
		case UPG_WAIT_76:
		{
			// 检查等待响应是否超时
			if (ucUpgCheckRespTimeout(UDS_SID_TRANSFER_DATA) != 0U)
			{
				break;
			}
			// 尝试从 ISO-TP 取数据
			if(ucCanTpGetMessage(aucDiagBuf,sizeof(aucDiagBuf),&usDiagLen) == 1U)
			{
				// 处理 7F 否定响应，1 ：已处理否定响应
				if (ucUpgHandleNrc(UDS_SID_TRANSFER_DATA) == 0U)
				{
					// 成功取得，判断收到 76 <seq> 肯定响应，且序号与本次发送一致
					if ((usDiagLen >= 2U) &&
						(aucDiagBuf[0] == 0x76U) &&
						(aucDiagBuf[1] == s_ucUpgBlockSeq))
					{
						// 此时 offset 尚未推进，重新计算出的就是本次已确认块的数据长度
						uint16_t usBlockLen = usUpgGetBlockDataLen();

						// 更新刷写到的字节位置
						s_ulUpgOffset += usBlockLen;

						// 块序列号递增，0xFF 后回绕到 0x00
						if (s_ucUpgBlockSeq == 0xFFU)
						{
							s_ucUpgBlockSeq = 0U;
						}
						else
						{
							s_ucUpgBlockSeq++;
						}

						// 如果没发完继续发，否则进入 0x37
						if (s_ulUpgOffset < s_ulUpgBinLen)
						{
							vUpgGotoState(UPG_SEND_36);
						}
						else
						{
							vUpgGotoState(UPG_SEND_37);
						}
					}
				}
			}
			break;
		}
		case UPG_SEND_37:
		{
			static const uint8_t aucData[] = {0x37U};
			// 发送对应的UDS以及做发送失败后的重试的时间判断
			(void)ucUpgTrySend(UDS_SID_REQUEST_TRANSFER_EXIT, aucData, (uint16_t)sizeof(aucData), UPG_WAIT_77);
			break;
		}
		case UPG_WAIT_77:
		{
			// 检查等待响应是否超时
			if (ucUpgCheckRespTimeout(UDS_SID_REQUEST_TRANSFER_EXIT) != 0U)
			{
				break;
			}
			// 尝试从 ISO-TP 取数据
			if(ucCanTpGetMessage(aucDiagBuf,sizeof(aucDiagBuf),&usDiagLen) == 1U)
			{
				// 处理 7F 否定响应，1 ：已处理否定响应
				if (ucUpgHandleNrc(UDS_SID_REQUEST_TRANSFER_EXIT) == 0U)
				{
					//成功取得,判断收到77肯定响应
					if ((usDiagLen >= 1U) && (aucDiagBuf[0] == 0x77U))
					{
						vUpgGotoState(UPG_DELAY_AFTER_77);
					}
				}
			}
			break;
		}
		case UPG_DELAY_AFTER_77:
		{
			if ((HAL_GetTick() - s_ulUpgTick) >= UPG_AFTER_77_DELAY_MS)
			{
				vUpgGotoState(UPG_SEND_11_01);
			}
			break;
		}
		case UPG_SEND_11_01:
		{
			static const uint8_t aucData[] = {0x11U,0x01U};
			// 发送 0x11 01 ECUReset，发送成功后回到 IDLE 并显示升级完成
			if (ucUpgTrySend(UDS_SID_ECU_RESET,
							 aucData,
							 (uint16_t)sizeof(aucData),
							 UPG_IDLE) != 0U)
			{
				vOledClearBuffer(OLED);
				char acLine[] = "success";
				vOledWriteStringToBuffer(30, 0, (uint8_t*)acLine, emOledFontSize_6x12, emOledPixelShowMode_Positive, OLED);
				vOledRefreshFromBuffer(OLED);
			}
			break;
		}
		case UPG_ERROR:
		{
			if (s_ucUpgErrorDrawn == 0U)
			{
				vOledClearBuffer(OLED);

				char acLine[24];
				// 错误码与对应 SID 已保存在 s_ucUpgNrc / s_ucUpgNrcSid 中，不依赖接收长度
				snprintf(acLine, sizeof(acLine), "NRC:%02X(SID:%02X)", s_ucUpgNrc, s_ucUpgNrcSid);
				vOledWriteStringToBuffer(30, 0, (uint8_t*)acLine, emOledFontSize_6x12, emOledPixelShowMode_Positive, OLED);

				vOledRefreshFromBuffer(OLED);
				s_ucUpgErrorDrawn = 1U;
			}
			if ((HAL_GetTick() - s_ulUpgErrorTick) >= 2000U)
			{
				s_emUpgState = UPG_IDLE;
			}
			break;
		}
	}
		
    /*
     * ================= 升级状态机约定 =================
     *
     * 通用规则：
     * 1. SEND_* 状态负责准备本次请求并调用 ucUpgTrySend()：
     *    - 发送成功：切换到下一状态并刷新 s_ulUpgTick；
     *    - 发送失败：在 UPG_TX_RETRY_TIMEOUT_MS 内重试，超时进入 UPG_ERROR，
     *      错误码为 UPG_NRC_TX_FAIL，错误 SID 为当前请求的 SID。
     * 2. WAIT_* 状态先调用 ucUpgCheckRespTimeout() 判断响应是否超时，
     *    再用 ucCanTpGetMessage() 取出完整响应，并调用 ucUpgHandleNrc()：
     *    - 7F <SID> 78：响应挂起，刷新 s_ulUpgTick 后继续等当前状态；
     *    - 其他 7F <SID> <NRC>：保存实际 SID/NRC 并进入 UPG_ERROR；
     *    - 超时：进入 UPG_ERROR，错误码为 UPG_NRC_TIMEOUT，SID 为当前等待的服务。
     * 3. 判断肯定响应时必须同时检查响应长度和响应字节，不能只看首字节。
     * 4. UPG_ERROR 使用 s_ucUpgNrc / s_ucUpgNrcSid 显示错误，不依赖 usDiagLen；
     *    停留 2000ms 后自动回到 UPG_IDLE。
     *
     * UPG_SEND_37 -> UPG_WAIT_77：
     * - SEND_37 发送 0x37 RequestTransferExit，成功后进入 UPG_WAIT_77；
     * - WAIT_77 期待肯定响应 77（至少 1 字节）；
     * - Bootloader 在 0x37 内先回 7F 37 78 再计算 CRC、写元数据，
     *   公共 NRC 处理会识别 0x78 并刷新等待计时；
     * - 收到 77 后进入 UPG_DELAY_AFTER_77。
     *
     * UPG_DELAY_AFTER_77：
     * - 收到 0x77 后等待 UPG_AFTER_77_DELAY_MS（当前 100ms），
     *   给 0x77 肯定响应留出发送完成时间；
     * - 等待时间到后进入 UPG_SEND_11_01。
     *
     * UPG_SEND_11_01：
     * - 发送 11 01 ECUReset，发送成功后回到 UPG_IDLE 并在 OLED 显示升级完成；
     * - 接收板收到 11 01 后回复 51 01 并复位，复位后由 Bootloader 校验元数据并跳转新 App。
     *
     * 错误码说明：
     * - UPG_NRC_TIMEOUT = 0xF0：本端等待响应超时；
     * - UPG_NRC_TX_FAIL = 0xF1：本端 ISO-TP 发送失败超时；
     * - 这两个是本地显示用错误码，不是标准 UDS NRC。
     */
}
#endif

/**
 * @brief   发送板业务任务
 */
void vCanAppSenderTask(void)
{
	// 用于接收 队列的数据
	stCanRxFrameTdf stFrame;
	
#if 0
	/* TP 回显测试已通过，测试数据保留备查 */
    static const uint8_t c_aucTpTestData[20] = {
        0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19,
        0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29
    };
#endif
	
#if (CAN_TEST_PROFILE == CAN_TEST_ALL_PASS)
	// 1. 定时发送
	if(ucTimDeviceGetFlag())
	{
		vTimDeviceClearFlag();
		
		vOledWriteStringToBuffer(6,0,(uint8_t*)"Tx:",emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);
		vOledWriteStringToBuffer(6,12,(uint8_t*)"Tim:",emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);
		vOledWriteStringToBuffer(6,36,(uint8_t*)"Tri:",emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);
		vOledWriteStringToBuffer(6,24,(uint8_t*)"Req:",emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);
		vOledWriteStringToBuffer(6,48,(uint8_t*)"Adc:",emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED); 
		
		s_aucAppTxData_Timing[0]++;
		s_aucAppTxData_Timing[1]++;
		s_aucAppTxData_Timing[2]++;
		s_aucAppTxData_Timing[3]++;
		if (ucDeviceCan_Transmit(&stTxMsg_Timing) == 0U)
		{
			vOledWriteHexToBuffer(30,12,stTxMsg_Timing.pucData,stTxMsg_Timing.ucDLC,emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);
		}
		
		/*-----------------------------------------------------------*/
		// ADC 周期上报（复用 100ms 节拍）
		uint16_t usAdcVal = usAdcDeviceGetValue();
		s_aucAppTxData_Adc[0] = (uint8_t)(usAdcVal & 0xFFU);
		s_aucAppTxData_Adc[1] = (uint8_t)(usAdcVal >> 8);
		s_aucAppTxData_Adc[2]++;			/* 帧序号：接收端可据此统计丢帧 */

		if (ucDeviceCan_Transmit(&stTxMsg_Adc) == 0U)
		{
			char acAdcLine[8];
			snprintf(acAdcLine, sizeof(acAdcLine), "%5u", usAdcVal);		/* 5 字符定宽，避免残留旧数字 */
			vOledWriteStringToBuffer(30,48,(uint8_t*)acAdcLine,emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);
		}
		/*-----------------------------------------------------------*/
		
		vOledRefreshFromBuffer(OLED);
	}
	
	
	// 2. 按键触发发送
	emButEventTdf emEventUp = emBtnGetCurEvent(BUTTON_UP);
	
	if (emEventUp == emBtnEvent_Click)
	{
#if 0
		/* TP 回显测试已通过，保留代码备查 */
        if (ucCanTpTransmit(CAN_ID_DIAG_REQ, c_aucTpTestData, 20) == 0U)
        {
			 // 放在第一行右侧 (x=30, y=0)，覆盖原位置
            vOledWriteStringToBuffer(30, 0, (uint8_t*)"TP Tx Start ", emOledFontSize_6x12, emOledPixelShowMode_Positive, OLED);
            vOledRefreshFromBuffer(OLED);
        }
#endif
		
		
		// 触发升级状态机，后续请求由 vSenderUpgradeTask() 周期轮询发送
#if (CAN_NODE_ROLE == CAN_NODE_SENDER)
		ucUpgradeStartReq = 1U;
#endif
		vBtnEventClear(BUTTON_UP);
	}
	
#if 0
	// 原 M4 手动下载测试序列，现已由 vSenderUpgradeTask() 状态机替代，保留代码备查
	static uint8_t s_ucTestStep = 0;
	static uint32_t s_ulLastTick = 0;

	if ((s_ucTestStep > 0U) && ((HAL_GetTick() - s_ulLastTick) >= 3000U))
	{
		stCanTxParamTdf stDiagReq;
		uint8_t test_data[8] = {0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55};
		char acLine[24];
		uint8_t ucSendSingle = 1U;   // 1: 用单帧发送；0: 已经用 ISO-TP 发送

		stDiagReq.ulID    = CAN_ID_DIAG_REQ;
		stDiagReq.ucDLC   = 8U;
		stDiagReq.pucData = test_data;
		stDiagReq.ulIDE   = CAN_ID_STD;
		stDiagReq.ulRTR   = CAN_RTR_DATA;

		switch (s_ucTestStep)
		{
			case 1U: // 立即：进编程会话
				test_data[0] = 0x02; test_data[1] = 0x10; test_data[2] = 0x02;
				snprintf(acLine, sizeof(acLine), "Send 10 02");
				s_ucTestStep = 2U;
				break;

			case 2U: // 3s：心跳
				test_data[0] = 0x02; test_data[1] = 0x3E; test_data[2] = 0x00;
				snprintf(acLine, sizeof(acLine), "Send 3E 00");
				s_ucTestStep = 3U;
				break;

			case 3U: // 6s：请求种子
				test_data[0] = 0x02; test_data[1] = 0x27; test_data[2] = 0x01;
				snprintf(acLine, sizeof(acLine), "Send 27 01");
				s_ucTestStep = 4U;
				break;

			case 4U: // 9s：发送密钥 12 34
				test_data[0] = 0x04; test_data[1] = 0x27; test_data[2] = 0x02;
				test_data[3] = 0x12; test_data[4] = 0x34;
				snprintf(acLine, sizeof(acLine), "Send 27 02");
				s_ucTestStep = 5U;
				break;

			case 5U: // 12s：擦除 App + 元数据页
				test_data[0] = 0x04; test_data[1] = 0x31; test_data[2] = 0x01;
				test_data[3] = 0xFF; test_data[4] = 0x00;
				snprintf(acLine, sizeof(acLine), "Send 31 Erase");
				s_ucTestStep = 6U;
				break;

			case 6U: // 15s：RequestDownload，11 字节，走 ISO-TP 多帧
			{
				static const uint8_t test_34_req[11] = {
					0x34U, 0x00U, 0x44U,
					0x08U, 0x00U, 0x40U, 0x00U,   // 地址 0x08004000，大端
					0x00U, 0x00U, 0x00U, 0x04U    // 长度 4，大端
				};

				if (ucCanTpTransmit(CAN_ID_DIAG_REQ, test_34_req, sizeof(test_34_req)) == 0U)
				{
					snprintf(acLine, sizeof(acLine), "Send 34 ReqDl");
				}
				else
				{
					snprintf(acLine, sizeof(acLine), "34 TP Fail");
				}

				ucSendSingle = 0U;   // 已经用 ISO-TP 发过，不再发单帧
				s_ucTestStep = 7U;
				break;
			}

			case 7U: // 发送 0x36 数据块
			{
				static const uint8_t test_36_req[6] = {
					0x36U, 0x01U, 0x11U, 0x22U, 0x33U, 0x44U
				};

				if (ucCanTpTransmit(CAN_ID_DIAG_REQ, test_36_req, sizeof(test_36_req)) == 0U)
				{
					snprintf(acLine, sizeof(acLine), "Send 36 Blk1");
				}
				else
				{
					snprintf(acLine, sizeof(acLine), "36 TP Fail");
				}

				ucSendSingle = 0U;
				s_ucTestStep = 8U;
				break;
			}

			case 8U: // 发送 0x37 请求退出传输
			{
				static const uint8_t test_37_req[1] = {0x37U};

				if (ucCanTpTransmit(CAN_ID_DIAG_REQ, test_37_req, sizeof(test_37_req)) == 0U)
				{
					snprintf(acLine, sizeof(acLine), "Send 37 Exit");
				}
				else
				{
					snprintf(acLine, sizeof(acLine), "37 TP Fail");
				}

				ucSendSingle = 0U;
				s_ucTestStep = 9U;
				break;
			}

			case 9U: // ECU 复位
				test_data[0] = 0x02; test_data[1] = 0x11; test_data[2] = 0x01;
				snprintf(acLine, sizeof(acLine), "Send 11 01");
				s_ucTestStep = 0U;
				break;

			default:
				ucSendSingle = 0U;
				s_ucTestStep = 0U;
				break;
		}

		if (ucSendSingle == 1U)
		{
			(void)ucDeviceCan_Transmit(&stDiagReq);
		}

		s_ulLastTick = HAL_GetTick();

		vOledWriteStringToBuffer(30, 36, (uint8_t*)acLine,
			emOledFontSize_6x12, emOledPixelShowMode_Positive, OLED);
		vOledRefreshFromBuffer(OLED);
	}
#endif
	
	if(s_ucTriggerFlag == 2U)
	{
		if (ucDeviceCan_Transmit(&stTxMsg_Trigger) == 0U)
		{
			s_ucTriggerFlag = 0U;
			vOledWriteHexToBuffer(30,36,stTxMsg_Trigger.pucData,stTxMsg_Trigger.ucDLC,emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);
			vOledRefreshFromBuffer(OLED);
		}
	}
	
	// 3. 请求接收处理
	while(ucDeviceCan_ReadRxFrame(&stFrame) == 1U)		// == 1表示队列里面有数据
	{
		/* 请求遥控帧：收到 0x789 标准遥控帧 */
		if(stFrame.stHeader.IDE == CAN_ID_STD && stFrame.stHeader.RTR == CAN_RTR_REMOTE && stFrame.stHeader.StdId == 0x789)
		{
			s_ucRequestFlag = 1;
		}
		/* 请求数据帧：收到 0x777 标准数据帧（仅作触发，不看数据） */
		if(stFrame.stHeader.IDE == CAN_ID_STD && stFrame.stHeader.RTR == CAN_RTR_DATA && stFrame.stHeader.StdId == 0x777)
		{
			s_ucRequestFlag = 1;
		}
		// UDS 响应入口：0x7E8 的 ISO-TP 报文交给 CanTp
		if (stFrame.stHeader.IDE == CAN_ID_STD && stFrame.stHeader.StdId == CAN_ID_DIAG_RESP)
        {
            vCanTpRxIndication(&stFrame);
        }
	}
	
#if 0
	// 原 ISO-TP 回显测试代码。升级流程中 UDS 响应由 vSenderUpgradeTask() 统一读取，
	// 此处不能再调用 ucCanTpGetMessage()，否则会抢先取走 50 02 等升级响应，导致状态机超时。
    uint8_t ucDiagRxBuf[64];
    uint16_t usDiagRxLen = 0U;
    
    if (ucCanTpGetMessage(ucDiagRxBuf, sizeof(ucDiagRxBuf), &usDiagRxLen) == 1U)
    {
        char acLine[24];
        
        if (ucDiagRxBuf[0] == 0x7F) // 通用否定响应解析
        {
            // 格式固定：7F SID NRC
            if (usDiagRxLen >= 3U)
            {
                snprintf(acLine, sizeof(acLine), "NRC:%02X(SID:%02X)", ucDiagRxBuf[2], ucDiagRxBuf[1]);
                vOledWriteStringToBuffer(30, 0, (uint8_t*)acLine, emOledFontSize_6x12, emOledPixelShowMode_Positive, OLED);
            }
        }
        else
        {
            // 不管什么服务，只要不是 7F，就说明成功了
            snprintf(acLine, sizeof(acLine), "OK Len:%u     ", usDiagRxLen);
            vOledWriteStringToBuffer(30, 0, (uint8_t*)acLine, emOledFontSize_6x12, emOledPixelShowMode_Positive, OLED);
            
            // （可选）如果你想看具体回了啥，可以在第二行把数据打印出来，需要提前把第二行的显示注释掉（目前显示的是定时数据）
            // vOledWriteHexToBuffer(30, 12, ucDiagRxBuf, usDiagRxLen, emOledFontSize_6x12, emOledPixelShowMode_Positive, OLED);
        }
        vOledRefreshFromBuffer(OLED);
    }
#endif

	// 不再每圈主循环无条件刷新 OLED：一次全屏刷新约十几毫秒，会拖慢 ISO-TP 连续帧发送。
	// 界面更新由 100ms 定时分支、按键触发分支及升级状态机内部自行刷新。
	
	if (s_ucRequestFlag == 1U)			/* 1 = 收到请求，数据尚未准备 */
	{
		s_aucAppTxData_Request[0]++;
		s_aucAppTxData_Request[1]++;
		s_aucAppTxData_Request[2]++;
		s_aucAppTxData_Request[3]++;
		s_ucRequestFlag = 2U;			/* 2 = 数据已备好，待发送 */
	}
	if (s_ucRequestFlag == 2U)
	{
		if (ucDeviceCan_Transmit(&stTxMsg_Request_DATA) == 0U)
		{
			s_ucRequestFlag = 0U;		/* 发送成功才清标志 */
			vOledWriteHexToBuffer(30,24,stTxMsg_Request_DATA.pucData,stTxMsg_Request_DATA.ucDLC,emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);
			vOledRefreshFromBuffer(OLED);
		}
	}

#else
	// 发送板 + 滤波档：按一下按钮发一条，调用测试层接口
	static uint32_t s_ulSent = 0;
	char acLine[24];

	/* 滤波档发送板不处理接收业务：清空队列，避免溢出计数持续增长 */
	while (ucDeviceCan_ReadRxFrame(&stFrame) == 1U)
	{
	}

	if (emBtnGetCurEvent(BUTTON_UP) == emBtnEvent_Click)
	{
		vBtnEventClear(BUTTON_UP);

		static uint8_t s_ucTestIdx = 0;
		vCanTestSendOneByIndex(s_ucTestIdx);
		s_ulSent++;

		snprintf(acLine, sizeof(acLine), "Tx %u/%u N:%lu",
					(unsigned)(s_ucTestIdx + 1U), (unsigned)ucCanTestGetFrameNum(), (unsigned long)s_ulSent);
		vOledWriteStringToBuffer(0,0,(uint8_t*)acLine,emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);

		vOledRefreshFromBuffer(OLED);

		s_ucTestIdx++;
		if (s_ucTestIdx >= ucCanTestGetFrameNum())
		{
			s_ucTestIdx = 0;
		}
	}
#endif
}
/**
 * @brief   接收板业务任务
 */
void vCanAppReceiverTask(void)
{
	stCanRxFrameTdf stFrame;
#if (CAN_TEST_PROFILE == CAN_TEST_ALL_PASS)
	// 1. 按键请求部分
	emButEventTdf emEventUp   = emBtnGetCurEvent(BUTTON_UP);
    emButEventTdf emEventDown = emBtnGetCurEvent(BUTTON_DOWN);
	if (emEventUp == emBtnEvent_Click)
	{
		if (ucDeviceCan_Transmit(&stTxMsg_Request_REMOTE) == 0U) {
			vBtnEventClear(BUTTON_UP);
		}
	}
	if (emEventDown == emBtnEvent_Click)
	{
		if (ucDeviceCan_Transmit(&stTxMsg_Request) == 0U) {
			vBtnEventClear(BUTTON_DOWN);
		}
	}
	
	// 2. 接收显示部分
	vOledWriteStringToBuffer(6,0,(uint8_t*)"Rx:",emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);
	vOledWriteStringToBuffer(6,12,(uint8_t*)"Tim:",emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);
	vOledWriteStringToBuffer(6,36,(uint8_t*)"Tri:",emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);
	vOledWriteStringToBuffer(6,24,(uint8_t*)"Req:",emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);
	vOledWriteStringToBuffer(6,48,(uint8_t*)"Adc:",emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);
	
	//从接收队列里面取数据给stFrame、并且判断是否有数据
	while (ucDeviceCan_ReadRxFrame(&stFrame) == 1U)
	{
		if(stFrame.stHeader.RTR == CAN_RTR_DATA)
		{
			// ---- 被监控的定时发送 ID 用于体现超时监控 ----
			if(stFrame.stHeader.IDE == CAN_ID_EXT && stFrame.stHeader.ExtId == CAN_ID_TIMING_MSG)
			{
				vCanTimeoutUpdate(CAN_ID_TIMING_MSG);
				vOledWriteHexToBuffer(30,12,stFrame.aucData,stFrame.stHeader.DLC,emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);
			}
			if(stFrame.stHeader.StdId == 0x555 && stFrame.stHeader.IDE == CAN_ID_STD)
			{
				vOledWriteHexToBuffer(30,36,stFrame.aucData,stFrame.stHeader.DLC,emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);
			}
			if(stFrame.stHeader.StdId == 0x666 && stFrame.stHeader.IDE == CAN_ID_STD)
			{
				vOledWriteHexToBuffer(30,24,stFrame.aucData,stFrame.stHeader.DLC,emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);
			}
			// ---- 解析 0x400 ADC 报文 ----
			if (stFrame.stHeader.IDE == CAN_ID_STD && 
				stFrame.stHeader.StdId == CAN_ID_ADC_MSG && 
				stFrame.stHeader.RTR == CAN_RTR_DATA)  
			{
				if (stFrame.stHeader.DLC >= 2U)                      /* 先校验长度再取值 */
				{
					vCanTimeoutUpdate(CAN_ID_ADC_MSG);               /* 喂狗 */
					uint16_t usVal = (uint16_t)stFrame.aucData[0]
								   | ((uint16_t)stFrame.aucData[1] << 8);
					char acAdcLine[8];
					/* 5 字符定宽：数值位数变化或超时恢复时都能完整覆盖旧内容 */
					snprintf(acAdcLine, sizeof(acAdcLine), "%5u", usVal);
					vOledWriteStringToBuffer(30, 48, (uint8_t*)acAdcLine, emOledFontSize_6x12, emOledPixelShowMode_Positive, OLED);
				}
			}
			// ---------------------------------
			// ---- 接收 UDS 报文 ----
			// 0x7E0 标准数据帧交给 ISO-TP 中间件拆包；只能调用一次
			if (stFrame.stHeader.IDE == CAN_ID_STD && stFrame.stHeader.StdId == CAN_ID_DIAG_REQ)
			{
				vCanTpRxIndication(&stFrame);
			}
			// ---------------------------------
		}
	}
	
#if 0
	// 3. 提取完整的 ISO-TP 请求，并原样返回（回显测试已通过，保留备查）
    uint8_t ucDiagReqBuf[64];
    uint16_t usDiagReqLen = 0U;
	
	if (ucCanTpGetMessage(ucDiagReqBuf, sizeof(ucDiagReqBuf), &usDiagReqLen) == 1U)
    {
        // 收到完整请求，原样发回给发送板 (Echo 测试)
        ucCanTpTransmit(CAN_ID_DIAG_RESP, ucDiagReqBuf, usDiagReqLen);
        
        // 在接收板第一行右侧显示已收到长报文并回显
        char acLine[24];
        snprintf(acLine, sizeof(acLine), "TP Rx:%u    ", usDiagReqLen);
        vOledWriteStringToBuffer(30, 0, (uint8_t*)acLine, emOledFontSize_6x12, emOledPixelShowMode_Positive, OLED);
    }
#endif
	
	if (ucCanTimeoutGetFlag(CAN_ID_TIMING_MSG) == 1U)
	{
		/* 超时标记写入 Tim 行数据区；恢复后 4 字节十六进制会完整覆盖 */
		vOledWriteStringToBuffer(30, 12, (uint8_t*)"T-OUT", emOledFontSize_6x12, emOledPixelShowMode_Positive, OLED);
	}
	if (ucCanTimeoutGetFlag(CAN_ID_ADC_MSG) == 1U)
	{
		/* 超时标记写入 Adc 行数据区；与正常显示的 5 字符定宽一致，互相覆盖 */
		vOledWriteStringToBuffer(30, 48, (uint8_t*)"T-OUT", emOledFontSize_6x12, emOledPixelShowMode_Positive, OLED);
	}
	vOledRefreshFromBuffer(OLED);

#else
	// 接收板 + 滤波档
	static uint32_t s_ulRxCnt = 0;
	char acLine[24];

	// 【修改】统一用 while 循环读取队列
	while (ucDeviceCan_ReadRxFrame(&stFrame) == 1U)
	{
		const char *pcType;
		uint32_t ulId;

		s_ulRxCnt++;

		if (stFrame.stHeader.IDE == CAN_ID_EXT)
		{
			pcType = (stFrame.stHeader.RTR == CAN_RTR_REMOTE) ? "Ext-R" : "Ext-D";
			ulId   = stFrame.stHeader.ExtId;
		}
		else
		{
			pcType = (stFrame.stHeader.RTR == CAN_RTR_REMOTE) ? "Std-R" : "Std-D";
			ulId   = stFrame.stHeader.StdId;
		}

		snprintf(acLine, sizeof(acLine), "%s 0x%08lX", pcType, (unsigned long)ulId);
		vOledWriteStringToBuffer(0,0,(uint8_t*)acLine,emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);

		// 【修改】用 stFrame.aucData
		vOledWriteHexToBuffer(0,12,stFrame.aucData,stFrame.stHeader.DLC,emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);

		snprintf(acLine, sizeof(acLine), "DLC:%lu Cnt:%lu",
					(unsigned long)stFrame.stHeader.DLC, (unsigned long)s_ulRxCnt);
		vOledWriteStringToBuffer(0,24,(uint8_t*)acLine,emOledFontSize_6x12,emOledPixelShowMode_Positive,OLED);
	}

	vOledRefreshFromBuffer(OLED);
#endif
}
