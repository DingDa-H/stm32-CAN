#include "can_tp_mid.h"
#include "stm32f1xx_hal.h" // 为了用 HAL_GetTick()

/* ================== 接收端私有变量定义 ================== */

// 接收状态机当前状态（默认空闲）
static emIsoTpRxState s_emRxState = emTpRxIdle;

// 接收长数据的组装缓冲区（大小由 can_cfg.h 决定，目前是 64）
static uint8_t s_aucRxBuffer[CAN_TP_RX_BUF_SIZE];

// 当前已经接收到的数据长度
static uint16_t s_usRxCurrentLen = 0U;

// 本次长数据传输的总长度（从首帧 FF 里解析出来的）
static uint16_t s_usRxTotalLen = 0U;

// 接收连续帧的超时时间戳
static uint32_t s_ulRxTimestamp = 0U;

// 接收完成标志位：1 表示应用层可以来取数据了
static uint8_t s_ucRxCompleteFlag = 0U;

// 期望收到的连续帧序列号（初始为 0，每次首帧到达时会重置为 1）
static uint8_t s_ucExpectedSn = 0U; 

/* ================== 发送端私有变量定义 ================== */

// 发送状态机当前状态
static emIsoTpTxState s_emTxState = emTpTxIdle;

// 发送长数据的内部暂存缓冲区
static uint8_t s_aucTxBuffer[CAN_TP_RX_BUF_SIZE];

// 待发送数据的总长度
static uint16_t s_usTxTotalLen = 0U;

// 当前已发送的数据长度
static uint16_t s_usTxCurrentLen = 0U;

// 当前连续帧的序列号（SN）
static uint8_t s_ucTxSn = 1U;

// 等待流控帧（FC）的超时时间戳
static uint32_t s_ulTxTimestamp = 0U;
/**
 * @brief 将接收到的底层 CAN 帧喂给 ISO-TP 状态机
 * “组包（重组）”的函数
 *  can帧指的是诊断报文拆分后的一部分首帧、连续帧1、连续帧2
 */
void vCanTpRxIndication(const stCanRxFrameTdf *pstFrame)
{
    if (pstFrame == NULL) return;

    // 1. 提取协议控制字节（PCI），即数据场的第 0 个字节
    uint8_t ucPci = pstFrame->aucData[0];
    
    // 2. 提取帧类型（高 4 位）
    uint8_t ucFrameType = ucPci >> 4;

    switch (ucFrameType)
    {
        case 0x0: // ================= 单帧 (SF) =================
		{
			// 长度在低 4 位
            uint8_t ucSfLen = ucPci & 0x0F; 
            
            // 判空保护
            if (ucSfLen > 7U) return; 

            // 把真实数据拷贝到接收缓冲区（跳过第 0 个字节的 PCI --[i + 1U]）
            for (uint8_t i = 0U; i < ucSfLen; i++)
            {
                s_aucRxBuffer[i] = pstFrame->aucData[i + 1U];
            }
            
            s_usRxCurrentLen = ucSfLen;
            s_usRxTotalLen = ucSfLen;
            s_ucRxCompleteFlag = 1U; // 标记：一帧发完了，应用层可以来拿了
			
			s_emRxState = emTpRxIdle; // <--- 【新增】强制复位状态机，防止上次未完成的接收干扰
            break;
		}
        case 0x1: // ================= 首帧 (FF) =================
		{
			// 长度在低 4 位（高 8 位） + 第 1 个字节（低 8 位）
            s_usRxTotalLen = ((uint16_t)(ucPci & 0x0F) << 8) | pstFrame->aucData[1];
            
            // 安全检查：如果总长度大于我们定义的缓冲区(64)，直接丢弃
            if (s_usRxTotalLen > CAN_TP_RX_BUF_SIZE) 
            {
                s_emRxState = emTpRxIdle; 
                return;
            }
			s_ucExpectedSn = 1U;
            // 首帧包含了实际的前 6 个字节数据（Data[2] ~ Data[7]）
            for (uint8_t i = 0U; i < 6U; i++)
            {
                s_aucRxBuffer[i] = pstFrame->aucData[i + 2U];
            }
            s_usRxCurrentLen = 6U;
            
            // 记录时间戳，开始防死锁倒计时
            s_ulRxTimestamp = HAL_GetTick();
            
            // 状态切换为：等待连续帧
            s_emRxState = emTpRxWaitCF;
            
            // 在这里调用底层函数，回复一个流控帧 (FC) 告诉对方继续发
            // 流控帧通常长这样：Data[0]=0x30, Data[1]=0x00, Data[2]=0x00, 其余0xCC
			// 1. 准备 8 字节的发送缓冲
            uint8_t aucFcData[8] = {0};
            
            // 2. 填充流控帧的协议数据
            aucFcData[0] = 0x30; // 0x30 = 流控帧 (高4位3) + 继续发送CTS (低4位0)
            aucFcData[1] = 0x00; // BS (Block Size) = 0，表示允许发送方一口气把剩余数据全发过来
            aucFcData[2] = 0x00; // STmin = 0，表示连续帧之间的间隔时间最小为0ms
            aucFcData[3] = 0xCC; // 填充字节 (习惯用法)
            aucFcData[4] = 0xCC; 
            aucFcData[5] = 0xCC;
            aucFcData[6] = 0xCC;
            aucFcData[7] = 0xCC;

            // 3. 构造发送参数结构体
            stCanTxParamTdf stTxMsg_FC = {
                .ulID    = CAN_ID_DIAG_RESP, 	// 0x7E8
                .ucDLC   = 8,
                .pucData = aucFcData,
                .ulIDE   = CAN_ID_STD,       	// 标准帧
                .ulRTR   = CAN_RTR_DATA,     	// 数据帧
            };

            // 4. 调用封装的底层发送函数
			// 判断底层发送是否成功、0为发送成功
			if (ucDeviceCan_Transmit(&stTxMsg_FC) != 0U)
			{
				s_emRxState = emTpRxIdle;		// 失败重置状态
			}
            break;
		}
            

        case 0x2: // ================= 连续帧 (CF) =================
		{
			// 1. 提取当前的序列号（Data[0] 的低 4 位）
			uint8_t ucCurrentSn = pstFrame->aucData[0] & 0x0F;
			if (ucCurrentSn == s_ucExpectedSn) 
			{
				// 把真实数据拷贝到接收缓冲区（跳过第 0 个字节的 PCI --[i + 1U]）
				for (uint8_t i = 0U; i < 7; i++)
				{
					s_aucRxBuffer[s_usRxCurrentLen] = pstFrame->aucData[i + 1U];
					s_usRxCurrentLen++;
					if(s_usRxCurrentLen >= s_usRxTotalLen)
					{
						// 状态切换为：接收完成
						s_emRxState = emTpRxIdle;
						// 置接收完成标志位
						s_ucRxCompleteFlag = 1U;
						break;
					}
				}

				// 3. 更新下一次期望的序号（核心回绕逻辑）
				s_ucExpectedSn++; 
				if (s_ucExpectedSn > 15U) 
				{
					s_ucExpectedSn = 0U; // 超过 15 就绕回 0
				}
			}
			 else
			{
				// 序列号对不上（丢包了或乱序了），直接放弃本次接收
				s_emRxState = emTpRxIdle;
			}
			break;
		}
           

        case 0x3:
		{
			// 流控帧 (FC) 是接收端回给发送端的，如果你只做接收，这里暂时不用管
            break;
		}
        default:
            break;
    }
}

/**
 * @brief   从接收缓冲区中提取完整的 ISO-TP 报文数据
 * @param   pucBuf 应用层提供的数据接收缓冲区指针
 * @param   pusLen 用于返回实际提取的数据字节长度
 * @retval  1U 成功提取完整报文；0U 当前无完整报文
 */
uint8_t ucCanTpGetMessage(uint8_t *pucBuf, uint16_t *pusLen)
{
    // 检查报文接收完成标志位
    if (s_ucRxCompleteFlag == 0U)
    {
        return 0U; 
    }

    // 将内部接收缓冲区中的数据拷贝至应用层提供的目标缓冲区
    for (uint16_t i = 0U; i < s_usRxCurrentLen; i++)
    {
        pucBuf[i] = s_aucRxBuffer[i];
    }
    
    // 返回实际接收的数据长度
    *pusLen = s_usRxCurrentLen; 

    // 清除完成标志位及长度计数器，复位接收状态
    s_ucRxCompleteFlag = 0U;
    s_usRxCurrentLen = 0U; 
    s_usRxTotalLen = 0U;

    return 1U; 
}

/**
 * @brief  ISO-TP 周期任务，处理 N_Cr 接收超时
 * @note   放在主循环 vtask() 中周期调用、N_Cr：接收端等待连续帧的时间
 */
void vCanTpMainFunction(void)
{
	 // ================== 1. 接收超时处理 (N_Cr) ==================
	if(s_emRxState == emTpRxWaitCF)
	{
		if((HAL_GetTick() - s_ulRxTimestamp) >= CAN_TP_N_CR_MS)
		{
			// 超时，丢弃当前接收数据，状态机复位
            s_emRxState = emTpRxIdle;
            s_usRxCurrentLen = 0U;
            s_usRxTotalLen = 0U;
		}
	}
	// ================== 2. 发送超时处理 (N_Bs) ==================
	if(s_emTxState == emTpTxWaitFC)
	{
		if((HAL_GetTick() - s_ulTxTimestamp) >= CAN_TP_N_BS_MS)
		{
			// 超时，丢弃当前接收数据，状态机复位
            s_emTxState = emTpTxIdle;
            s_usTxCurrentLen = 0U;
            s_usTxTotalLen = 0U;
		}
	}
	// ================== 3. 连续帧发送调度 ==================
    if (s_emTxState == emTpTxSendCF)
    {
		uint8_t aucTxData[8] = {0};
		
        // 1. 检查邮箱是否有空位 (为了保持分层，请在 can_device.c 封装一个查空闲邮箱的接口，或者直接调用 HAL 库)
        if (ucDeviceCan_GetTxMailboxFreeLevel() > 0U)
        {
            // 2. 计算剩余长度和本次要发送的长度（最多7字节）
            uint16_t usRemaining = s_usTxTotalLen - s_usTxCurrentLen;
			uint8_t ucBytesToSend = 0U;
			if(usRemaining >= 7U)
			{
				ucBytesToSend = 7U;
			}
            else
			{
				ucBytesToSend = (uint8_t)usRemaining;
			}
            // 3. 组装连续帧的首字节\0x20表示高四位的连续帧、后面低四位指序列号
            aucTxData[0] = 0x20 | (s_ucTxSn & 0x0F);
            
            // 4. 拷贝数据
            for (uint8_t i = 0U; i < ucBytesToSend; i++)
            {
                aucTxData[i + 1U] = s_aucTxBuffer[s_usTxCurrentLen + i];
            }
            // 5. 设置 stTxMsg 并调用 ucDeviceCan_Transmit 发送
            stCanTxParamTdf stTxMsg_CF = {
                .ulID    = CAN_ID_DIAG_RESP,  // 诊断仪id
                .ucDLC   = 8,
                .pucData = aucTxData,
                .ulIDE   = CAN_ID_STD,       // 标准帧
                .ulRTR   = CAN_RTR_DATA,     // 数据帧
            };
            ucDeviceCan_Transmit(&stTxMsg_CF);
            // 6. 发送成功后：更新已发送长度、序列号自增并回绕、判断是否发完(切回 Idle)
			s_usTxCurrentLen = s_usTxCurrentLen + ucBytesToSend;
			s_ucTxSn++;
			if (s_ucTxSn > 15U)
			{
				s_ucTxSn = 0U;
			}
			// 若已发送长度达到总长度，说明全部发送完毕
            if (s_usTxCurrentLen >= s_usTxTotalLen)
            {
                s_emTxState = emTpTxIdle;
            }
        }
    }
}


/**
 * @brief   发送长数据函数
 * @param   pucData 指要发送的数据首地址	（UDS组装完成、准备下发的诊断载荷，不含N_PCI）
 * @param   usLen   数据长度			（诊断载荷字节长度）
 * @retval  0U 成功，1U 失败
 * @note    pucData对应的是数据本身，其中不包含填充字符、以及N_PCI（单帧、多帧的开头）
 * @note    UDS 长报文 → 拆成多个 CAN 帧（FF、CF）
 */
uint8_t ucCanTpTransmit(const uint8_t *pucData, uint16_t usLen)
{
    // 1. 参数合法性检查与状态检查（若当前非空闲状态则拒绝请求）
    if (pucData == NULL || usLen == 0U || usLen > CAN_TP_RX_BUF_SIZE || s_emTxState != emTpTxIdle)
    {
        return 1U;
    }

    // 2. 将应用层数据拷贝至内部发送缓冲区
    for (uint16_t i = 0U; i < usLen; i++)
    {
        s_aucTxBuffer[i] = pucData[i];
    }
    s_usTxTotalLen = usLen;
    s_usTxCurrentLen = 0U;

    stCanTxParamTdf stTxMsg = {
        .ulID    = CAN_ID_DIAG_RESP,		//板子回复 PC 的响应 ID
        .ulIDE   = CAN_ID_STD,				//标准格式
        .ulRTR   = CAN_RTR_DATA,			//数据帧
        .pucData = NULL,					//数据为空
		.ucDLC   = 8U,						//统一在此处设置 DLC 为 8
    };
    
    uint8_t aucTxData[8] = {0};
    stTxMsg.pucData = aucTxData;

    if (usLen <= 7U) 
    {
        // ============ 单帧 (SF) 发送逻辑 ============
        // PCI 长度为 usLen 本身，数据从 aucTxData[1] 开始
		
		// 填充首字节的 PCI 长度、拷贝数据
        aucTxData[0] = (uint8_t)usLen;
		aucTxData[0] = aucTxData[0] & 0x0F; 	// 高四位为0、单帧标志
		for (uint16_t i = 0U; i < usLen; i++)
		{
			aucTxData[i + 1U] = s_aucTxBuffer[i];
		}
		for (uint16_t j = 0U; j < 7 - usLen; j++)
		{
			aucTxData[j + usLen + 1] = 0x55;
		}
		stTxMsg.pucData = aucTxData;
		stTxMsg.ucDLC 	= 8U;
		
		// 判断底层发送是否成功
        if (ucDeviceCan_Transmit(&stTxMsg) == 0U)
        {
            s_emTxState = emTpTxIdle;
            return 0U; // 发送成功
        }
        else
        {
            s_emTxState = emTpTxIdle; // 保持空闲
            return 1U; // 发送失败，如实反馈给应用层
        }
    }
    else 
    {
        // ============ 首帧 (FF) 发送逻辑 ============
		// 填充首字节(0x1x)及第二字节长度
		// 第一个字节的后四位以及第二个字节，总计12位，所以usLen >> 8
		// 高 4 位为 1 (首帧标志)，低 4 位为总长度的高 4 位、(usLen >> 8) & 0x0FU)有些多余但**符合 MISRA、规范习惯**
        aucTxData[0] = (uint8_t)(0x10U | ((usLen >> 8) & 0x0FU));
        aucTxData[1] = (uint8_t)(usLen & 0xFFU);
        // 数据拷贝及发送逻辑
        for (uint16_t i = 0U; i < 6U; i++)
		{
			aucTxData[i + 2U] = s_aucTxBuffer[i];
		}
		
		stTxMsg.pucData = aucTxData;
		stTxMsg.ucDLC   = 8U;
        
        // 调用底层发送，并判断是否成功
        if (ucDeviceCan_Transmit(&stTxMsg) == 0U)
        {
            // 发送成功，更新状态与变量
            s_usTxCurrentLen = 6U;             // 已发送长度
            s_ucTxSn = 1U;                     // 初始序列号
            s_ulTxTimestamp = HAL_GetTick();   // 记录发送时刻，用于 N_Bs 超时
            s_emTxState = emTpTxWaitFC;        // 状态切换为等待流控帧
            return 0U;                         // 成功返回 0
        }
        else
        {
            // 发送失败，保持空闲状态
            s_emTxState = emTpTxIdle;
            return 1U;                         // 失败返回 1
        }
    }
}


