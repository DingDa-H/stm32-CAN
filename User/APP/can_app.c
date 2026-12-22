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
#include "main.h"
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
	
	// 定义静态变量用于状态机
	static uint8_t s_ucTestStep = 0;
	static uint32_t s_ulLastTick = 0;
	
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
		
		s_ucTestStep = 1U;
		s_ulLastTick = HAL_GetTick() - 3000U;   // 第一步立即发
		vBtnEventClear(BUTTON_UP);

		vOledWriteStringToBuffer(30, 48, (uint8_t*)"M4 Test     ",
			emOledFontSize_6x12, emOledPixelShowMode_Positive, OLED);
		vOledRefreshFromBuffer(OLED);
		// 构造单帧 0x10 03 请求 (ID: 0x7E0)
//		stCanTxParamTdf stDiagReq;
//		    
//		uint8_t test_data[8] = {0x02, 0x27, 0x01, 0x55, 0x55, 0x55, 0x55, 0x55};
//		
//        stDiagReq.ulID = CAN_ID_DIAG_REQ;    // 0x7E0
//        stDiagReq.ucDLC = 8;
//        stDiagReq.pucData = test_data;	 // 发送数据缓冲区指针
//        stDiagReq.ulIDE = CAN_ID_STD;
//        stDiagReq.ulRTR = CAN_RTR_DATA;
//        
//        ucDeviceCan_Transmit(&stDiagReq);    // 发出请求
		
		/* 数据只在事件到达时自增一次，失败重发的是同一帧 */
//		s_aucAppTxData_Trigger[0]++;
//		s_aucAppTxData_Trigger[1]++;
//		s_aucAppTxData_Trigger[2]++;
//		s_aucAppTxData_Trigger[3]++;
//		s_ucTriggerFlag = 2U;			/* 2 = 数据已备好，待发送 */
		vBtnEventClear(BUTTON_UP);
	}
	
	// 2. 按键触发发送（Bootloader M4 下载测试序列）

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
	
#if 1
	// ---- 提取 ISO-TP 完整的回显数据（回显测试已通过，保留备查）----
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

    vOledRefreshFromBuffer(OLED);
	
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
