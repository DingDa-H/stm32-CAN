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

// 记录本次长数据传输的目标 ID，用于连续帧调度
static uint32_t s_ulTxTargetId = 0U;

// 接收方要求的块大小（BS）
static uint8_t s_ucTxBlockSize = 0U;

// 当前块已发送的帧数计数
static uint8_t s_ucTxBlockCount = 0U;

// 接收方要求的最小间隔时间（STmin，单位 ms）
static uint8_t s_ucTxStmin = 0U;

// 记录上一帧 CF 的发送时刻，用于 STmin 控制
static uint32_t s_ulTxCfTimestamp = 0U;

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
 * @brief 组包函数
 * 同时也是接收、发送状态机共用的事件驱动函数
 * 将接收到的底层 CAN 帧拼成完整 UDS 报文
 *  can帧指的是诊断报文拆分后的一部分首帧、连续帧1、连续帧2
 */
void vCanTpRxIndication(const stCanRxFrameTdf *pstFrame)
{
	// 补充：空指针校验与 DLC 基础校验（防止读取 Data[0] 时越界）
    if ((pstFrame == NULL) || (pstFrame->stHeader.DLC == 0U))
    {
        return;
    }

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
            
            // 单帧长度必须为 1~7，零长度按非法帧丢弃
            if ((ucSfLen == 0U) || (ucSfLen > 7U))
            {
                return;
            }

			// DLC 校验：确保收到的字节数足够涵盖声明的数据长度（PCI 1 字节 + 数据长度）
			if (pstFrame->stHeader.DLC < (ucSfLen + 1U)) 
            {
                return; 
            }
            // 把真实数据拷贝到接收缓冲区（跳过第 0 个字节的 PCI --[i + 1U]）
            for (uint8_t i = 0U; i < ucSfLen; i++)
            {
                s_aucRxBuffer[i] = pstFrame->aucData[i + 1U];
            }
            
            s_usRxCurrentLen = ucSfLen;
            s_usRxTotalLen = ucSfLen;
            s_ucRxCompleteFlag = 1U; // 标记：一帧发完了，应用层可以来拿了
			
			s_emRxState = emTpRxIdle; // 强制复位状态机，防止上次未完成的接收干扰
            break;
		}
        case 0x1: // ================= 首帧 (FF) =================
		{
			// 首帧必须是完整的 8 字节
            if (pstFrame->stHeader.DLC != 8U)
            {
                // 非法首帧：放弃可能正在进行的旧接收，避免旧状态残留到 N_Cr 超时
                s_emRxState = emTpRxIdle;
                s_usRxCurrentLen = 0U;
                s_usRxTotalLen = 0U;
                s_ucRxCompleteFlag = 0U;
                s_ucExpectedSn = 0U;
                return;
            }
			// 总长度高 4 位在 PCI 低 4 位，低 8 位在 Data[1]
            s_usRxTotalLen = ((uint16_t)(ucPci & 0x0F) << 8) | pstFrame->aucData[1];

            // DLC 已在上方校验；此处只校验总长度：必须大于 7（否则应使用单帧），且不能超过接收缓冲区
            if ((s_usRxTotalLen <= 7U) || (s_usRxTotalLen > CAN_TP_RX_BUF_SIZE))
            {
				s_emRxState = emTpRxIdle;
				s_usRxCurrentLen = 0U;
				s_usRxTotalLen = 0U;
				s_ucRxCompleteFlag = 0U;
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
            // 流控帧通常长这样：Data[0]=0x30, Data[1]=0x00, Data[2]=0x00, 其余0x55
			// 1. 准备 8 字节的发送缓冲，未用字节统一填 0x55
            uint8_t aucFcData[8] = {0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55};
            
            // 2. 填充流控帧的协议数据
            aucFcData[0] = 0x30; // 0x30 = 流控帧 (高4位3) + 继续发送CTS (低4位0)
            aucFcData[1] = 0x00; // BS (Block Size) = 0，表示允许发送方一口气把剩余数据全发过来
            aucFcData[2] = 0x00; // STmin = 0，表示连续帧之间的间隔时间最小为0ms

			// 如果收到的是 REQ (0x7E0)，说明我是 ECU，流控帧用 RESP (0x7E8) 回
            // 如果收到的是 RESP (0x7E8)，说明我是 Tester，流控帧用 REQ (0x7E0) 回
            uint32_t ulFcTxId = (pstFrame->stHeader.StdId == CAN_ID_DIAG_REQ) ? CAN_ID_DIAG_RESP : CAN_ID_DIAG_REQ;
			
            // 3. 构造发送参数结构体
            stCanTxParamTdf stTxMsg_FC = {
                .ulID    = ulFcTxId, 			// 0x7E8
                .ucDLC   = 8,
                .pucData = aucFcData,
                .ulIDE   = CAN_ID_STD,       	// 标准帧
                .ulRTR   = CAN_RTR_DATA,     	// 数据帧
            };

            // 4. 调用封装的底层发送函数
			// 判断底层发送是否成功、0为发送成功
			if (ucDeviceCan_Transmit(&stTxMsg_FC) != 0U)
			{
				s_usRxCurrentLen = 0U;
				s_usRxTotalLen = 0U;
				s_ucRxCompleteFlag = 0U;
				s_emRxState = emTpRxIdle;		// 失败重置状态
			}
            break;
		}
            

        case 0x2: // ================= 连续帧 (CF) =================
		{
			if (s_emRxState != emTpRxWaitCF) { return; }
			
			// DLC 校验：连续帧必须是完整的 8 字节
            if (pstFrame->stHeader.DLC != 8U)
            {
                return; // 丢弃该异常帧，等待下一次正常重传
            }
			// 1. 提取当前的序列号（Data[0] 的低 4 位）
			uint8_t ucCurrentSn = pstFrame->aucData[0] & 0x0F;
			
			if (ucCurrentSn == s_ucExpectedSn) 
			{
				//收到合法的 CF，立刻刷新接收时间戳
				s_ulRxTimestamp = HAL_GetTick();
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
				s_usRxCurrentLen = 0U;
				s_usRxTotalLen = 0U;
				s_ucRxCompleteFlag = 0U;
			}
			break;
		}
           

        case 0x3:
		{
			// 检查当前是否处于等待流控帧的发送状态
            if (s_emTxState == emTpTxWaitFC)
            {
				// FC 帧至少需要包含 PCI、BS、STmin 三个字节
                if (pstFrame->stHeader.DLC < 3U)
                {
                    return; 								// 长度不够，直接丢弃，继续等下一个流控帧
                }
                uint8_t ucFlowStatus = ucPci & 0x0F; 		// 提取流控状态（低 4 位）
                
                if (ucFlowStatus == 0U)	 					// 0 = CTS (Clear To Send)
                {
                    // 提取 BS 和 STmin
                    s_ucTxBlockSize = pstFrame->aucData[1];

                    // STmin 按 ISO 15765-2 编码处理：
                    // 0x00~0x7F 直接使用；0xF1~0xF9 为 100~900us，1ms tick 下按 1ms；
                    // 其余保留值按最大 0x7F（127ms）处理
                    uint8_t ucRawStmin = pstFrame->aucData[2];
                    if ((ucRawStmin >= 0xF1U) && (ucRawStmin <= 0xF9U))
                    {
                        s_ucTxStmin = 1U;
                    }
                    else if (ucRawStmin > 0x7FU)
                    {
                        s_ucTxStmin = 0x7FU;
                    }
                    else
                    {
                        s_ucTxStmin = ucRawStmin;
                    }

                    s_ucTxBlockCount = 0U;         			// 块内已发送计数清零
					
					s_ulTxCfTimestamp = HAL_GetTick(); 		// 收到 CTS 时，重置发送时间戳，避免受上一笔传输影响
                    s_emTxState = emTpTxSendCF;    			// 切换状态，开始发送 CF
                }
                else if (ucFlowStatus == 1U) 				// 1 = WAIT
                {
                    // 对方让等，重启 N_Bs 超时计时器，状态保持 emTpTxWaitFC
                    s_ulTxTimestamp = HAL_GetTick(); 
                }
                else if (ucFlowStatus == 2U) 				// 2 = OVFLW (Overflow)
                {
                    // 对方溢出，中止发送
                    s_emTxState = emTpTxIdle; 
                    s_usTxCurrentLen = 0U;
                    s_ucTxBlockCount = 0U;
                }
            }
            break;
		}
        default:
            break;
    }
}

/**
 * @brief   从接收缓冲区中提取完整的 ISO-TP 报文数据
 * @param   pucBuf   应用层提供的数据接收缓冲区指针
 * @param   usMaxLen 应用层缓冲区容量（字节）
 * @param   pusLen   用于返回实际提取的数据字节长度
 * @retval  1U 成功提取完整报文；0U 当前无完整报文、参数错误或缓冲区不足
 * @note    缓冲区不足时丢弃当前报文，避免越界写入
 */
uint8_t ucCanTpGetMessage(uint8_t *pucBuf, uint16_t usMaxLen, uint16_t *pusLen)
{
	// 防御性判空（HardFault 保护）
    if ((pucBuf == NULL) || (pusLen == NULL))
    {
        return 0U;
    }
    // 检查报文接收完成标志位
    if (s_ucRxCompleteFlag == 0U)
    {
        return 0U; 
    }

    // 容量校验：调用方缓冲区必须能容纳整条报文
    if (s_usRxCurrentLen > usMaxLen)
    {
        s_ucRxCompleteFlag = 0U;
        s_usRxCurrentLen = 0U;
        s_usRxTotalLen = 0U;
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
			s_ucRxCompleteFlag = 0U;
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
		// 如果距离上一次成功发送一帧 CF，已经超过 N_Cs 时间，说明总线严重故障
        if ((HAL_GetTick() - s_ulTxCfTimestamp) >= CAN_TP_N_CS_MS)
        {
            // 强制中止发送，完整复位发送状态，避免残留长度/序号影响下一次传输
            s_emTxState = emTpTxIdle;
            s_usTxTotalLen = 0U;
            s_usTxCurrentLen = 0U;
            s_ucTxSn = 1U;
            s_ucTxBlockSize = 0U;
            s_ucTxBlockCount = 0U;
            s_ucTxStmin = 0U;
            s_ulTxTimestamp = 0U;
            s_ulTxCfTimestamp = 0U;
            return; // 退出本次任务
        }
		// 未用字节统一填 0x55
		uint8_t aucTxData[8] = {0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55};
		
        // 1. 只有全部发送邮箱空闲时才装入下一帧 CF，保证同一时刻只有一帧 CF 等待发送
        //    （即使 TXFP=0，也不会出现后装入低号邮箱的 CF 被优先发出导致乱序）
        if (ucDeviceCan_GetTxMailboxFreeLevel() == 3U)
        {
			// 检查距离上一帧发送是否已经满足 STmin 的最小间隔
			if ((HAL_GetTick() - s_ulTxCfTimestamp) < s_ucTxStmin)
            {
                return; // 时间没到，直接退出，等下一次主循环
            }
			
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
                .ulID    = s_ulTxTargetId,  		// 诊断仪id
                .ucDLC   = 8,
                .pucData = aucTxData,
                .ulIDE   = CAN_ID_STD,       		// 标准帧
                .ulRTR   = CAN_RTR_DATA,     		// 数据帧
            };
			
            
			if (ucDeviceCan_Transmit(&stTxMsg_CF) == 0U)
			{
                
                // 发送成功，记录当前发送时刻，用于下一次 STmin 计算
                s_ulTxCfTimestamp = HAL_GetTick();

                // 更新已发送长度
				s_usTxCurrentLen = s_usTxCurrentLen + ucBytesToSend;
                
                // 序列号自增并回绕
				s_ucTxSn++;
				if (s_ucTxSn > 15U)
				{
					s_ucTxSn = 0U;
				}
                
                // 当前块内已发送的帧数加 1
                s_ucTxBlockCount++; 
				
                // 若已发送长度达到总长度，说明全部发送完毕
				if (s_usTxCurrentLen >= s_usTxTotalLen)
				{
					s_emTxState = emTpTxIdle;
				}
                // 如果对方规定了 BS > 0，且我们当前块已经发满了 BS 帧
                else if ((s_ucTxBlockSize > 0U) && (s_ucTxBlockCount >= s_ucTxBlockSize))
                {
                    // 必须停下来，退回到等待 FC 的状态
                    s_emTxState = emTpTxWaitFC;
                    // 重启 N_Bs 超时计时器，等待对方发来下一个流控帧
                    s_ulTxTimestamp = HAL_GetTick(); 
                }
			}
        }
    }
}

/**
 * @brief   发送长数据函数
 * @param   ulTxId  目标 CAN ID (请求用 0x7E0，响应用 0x7E8)
 * @param   pucData 指要发送的数据首地址	（UDS组装完成、准备下发的诊断载荷，不含N_PCI）
 * @param   usLen   数据长度			（诊断载荷字节长度）
 * @retval  0U 成功，1U 失败
 * @note    pucData对应的是数据本身，其中不包含填充字符、以及N_PCI（单帧、多帧的开头）
 * @note    UDS 长报文 → 拆成多个 CAN 帧（FF、CF）
 */
uint8_t ucCanTpTransmit(uint32_t ulTxId, const uint8_t *pucData, uint16_t usLen)
{
    // 1. 参数合法性检查与状态检查（若当前非空闲状态则拒绝请求）
    if (pucData == NULL || usLen == 0U || usLen > CAN_TP_RX_BUF_SIZE || s_emTxState != emTpTxIdle)
    {
        return 1U;
    }

	s_ulTxTargetId = ulTxId; 				// 记录本次发送的目标 ID
	
    // 2. 将应用层数据拷贝至内部发送缓冲区
    for (uint16_t i = 0U; i < usLen; i++)
    {
        s_aucTxBuffer[i] = pucData[i];
    }
    s_usTxTotalLen = usLen;
    s_usTxCurrentLen = 0U;

    stCanTxParamTdf stTxMsg = {
        .ulID    = ulTxId,					//使用传入的 ID
        .ulIDE   = CAN_ID_STD,				//标准格式
        .ulRTR   = CAN_RTR_DATA,			//数据帧
        .pucData = NULL,					//数据为空
		.ucDLC   = 8U,						//统一在此处设置 DLC 为 8
    };
    
    uint8_t aucTxData[8] = {0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55};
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

/**
 * @brief 内部私有函数：强制清理收发状态机及所有相关变量
 */
static void vCanTpResetState(void)
{
    // 清理接收端
    s_emRxState = emTpRxIdle;
    s_usRxCurrentLen = 0U;
    s_usRxTotalLen = 0U;
    s_ulRxTimestamp = 0U;
    s_ucRxCompleteFlag = 0U;
    s_ucExpectedSn = 0U;

    // 清理发送端
    s_emTxState = emTpTxIdle;
    s_usTxTotalLen = 0U;
    s_usTxCurrentLen = 0U;
    s_ucTxSn = 1U;
    s_ulTxTimestamp = 0U;
    
    // 清理流控参数（如果你添加了完整的流控）
    s_ucTxBlockSize = 0U;
    s_ucTxBlockCount = 0U;
    s_ucTxStmin = 0U;
    s_ulTxCfTimestamp = 0U;
}

/**
 * @brief   ISO-TP 模块初始化（在 vCanAppInit 中调用）
 */
void vCanTpInit(void)
{
    vCanTpResetState();
}

/**
 * @brief   ISO-TP 传输中止（在 Bus-Off 恢复后调用）
 */
void vCanTpAbort(void)
{
    vCanTpResetState();
}
