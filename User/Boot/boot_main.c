#include "stm32f1xx_hal.h"
#include "project.h"
#include "can_device.h"
#include "can_tp_mid.h"
#include "boot_crc.h"
#include "boot_uds.h"

CAN_HandleTypeDef hcan;

// CAN 接收中断和状态改变中断的入口函数
void USB_LP_CAN1_RX0_IRQHandler(void)
{
    HAL_CAN_IRQHandler(&hcan);
}

void CAN1_SCE_IRQHandler(void)
{
    HAL_CAN_IRQHandler(&hcan);
}

// CAN 硬件初始化
void vBootCanInit(void)
{
    hcan.Instance = CAN1;

    hcan.Init.Prescaler = 6;
    hcan.Init.SyncJumpWidth = CAN_SJW_2TQ;
    hcan.Init.TimeSeg1 = CAN_BS1_8TQ;
    hcan.Init.TimeSeg2 = CAN_BS2_3TQ;
    hcan.Init.Mode = CAN_MODE_NORMAL;
	hcan.Init.TimeTriggeredMode = DISABLE;
	hcan.Init.AutoBusOff = DISABLE;
	hcan.Init.AutoWakeUp = DISABLE;
	hcan.Init.AutoRetransmission = ENABLE;
	hcan.Init.ReceiveFifoLocked = DISABLE;
	/* 按请求顺序发送：同一 ID 的多帧连续帧不能按邮箱号插队，否则接收端会报序列号错误 */
	hcan.Init.TransmitFifoPriority = ENABLE;
    HAL_CAN_Init(&hcan);
    
    // 全通滤波（为了先测通，接收所有报文）
    CAN_FilterTypeDef sFilterConfig = {0};
    sFilterConfig.FilterBank = 0;
    sFilterConfig.FilterMode = CAN_FILTERMODE_IDMASK;
    sFilterConfig.FilterScale = CAN_FILTERSCALE_32BIT;
    sFilterConfig.FilterActivation = ENABLE;
    HAL_CAN_ConfigFilter(&hcan, &sFilterConfig);
    
    vCanDeviceStart();
}






// 函数指针类型
typedef void (*pFunction)(void);

// 声明 SystemClock_Config
static void SystemClock_Config(void);

void Error_Handler(void);

// 检查并跳转
void vBootJumpToApp(void)
{
    pFunction jump_to_application;
    
    // 1. 检查 MSP (栈顶地址)：App 区的头 4 个字节
	// 获取BOOT_APP_BASE_ADDR这个地址里存储的信息（栈顶 MSP）
    uint32_t stack_pointer = *(volatile uint32_t*)BOOT_APP_BASE_ADDR;
	
	// 校验MSP需要 8 字节对齐（即：这个地址一定是 8 的整数倍。）以及在RAM 范围里（0x20000000 到 0x20005000
    if (stack_pointer < 0x20000000U || stack_pointer > 0x20005000U || (stack_pointer & 0x7U) != 0U) 
    {
        return; // 不合法，死等
    }

    // 2. 检查 Reset_Handler (复位向量)App 区第 5~8 字节
    uint32_t reset_handler = *(volatile uint32_t*)(BOOT_APP_BASE_ADDR + 4);
    if (reset_handler < BOOT_APP_BASE_ADDR || reset_handler > BOOT_APP_END_ADDR || (reset_handler & 0x1U) == 0U)
    {
        return; // 不合法，死等
    }
	// 3.  元数据校验
    const stBootMetaTdf *pstMeta = (const stBootMetaTdf *)BOOT_META_ADDR;

    if (pstMeta->ulMagic != BOOT_MAGIC)
    {
        return;
    }

    if ((pstMeta->ulAppLen == 0U) || (pstMeta->ulAppLen > BOOT_APP_SIZE))
    {
        return;
    }
	/* 对 BOOT_APP_BASE_ADDR 起 pstMeta->ulAppLen 字节计算 CRC32 */;
    uint32_t ulCrc = ulBootCrc32((const uint8_t *)(uintptr_t)BOOT_APP_BASE_ADDR,pstMeta->ulAppLen);

	//对 0x08004000 起 ulAppLen 字节算 CRC32与元数据里的 ulCrc32 比较
    if (ulCrc != pstMeta->ulCrc32)
    {
        return;
    }
	
	// 停 CAN，并取消中断通知
	if (hcan.Instance == CAN1)
	{
		(void)HAL_CAN_DeactivateNotification(&hcan,
			CAN_IT_RX_FIFO0_MSG_PENDING | CAN_IT_BUSOFF | CAN_IT_ERROR);
		(void)HAL_CAN_Stop(&hcan);
	}
	
    // 3. 跳转准备：关中断，关 SysTick
    __disable_irq();
    SysTick->CTRL = 0;
    
	// 清除所有可能挂起的中断标志位
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk; // 清除 SysTick 挂起位
    NVIC->ICER[0] = 0xFFFFFFFFU;        // 关闭所有外部中断
    NVIC->ICER[1] = 0xFFFFFFFFU;
    NVIC->ICPR[0] = 0xFFFFFFFFU;        // 清除所有外部中断的挂起标志
    NVIC->ICPR[1] = 0xFFFFFFFFU;
	
    // 4. 重定向向量表
    SCB->VTOR = BOOT_APP_BASE_ADDR;
    
    // 5. 设置 MSP
    __set_MSP(stack_pointer);
    
    // 6. 跳转到 App
    jump_to_application = (pFunction)reset_handler;
    jump_to_application();
}

int main(void)
{
    HAL_Init();
    SystemClock_Config();
    
	// 1. 初始化 CAN 和 TP 协议栈、UDS初始化
    vBootCanInit();
    vCanTpInit();
	vBootUdsInit();
	
    uint32_t start_tick = HAL_GetTick();
    uint8_t is_jump_checked = 0U; 		// 是否已经尝试过跳转

    // 如果代码能走到这里，说明没有合法的 App，死循环等待刷写
    while (1)
    {
		vCanTpMainFunction();			//轮询处理 CAN 报文
		
		stCanRxFrameTdf stFrame;
		
		//读取数据
        while (ucDeviceCan_ReadRxFrame(&stFrame) == 1U)
        {
            if ((stFrame.stHeader.IDE == CAN_ID_STD) &&
                (stFrame.stHeader.StdId == CAN_ID_DIAG_REQ))
            {
				//Tp的组包函数
                vCanTpRxIndication(&stFrame);
            }
        }

		 // --- 第二步：如果收到完整请求，分发处理 ---
        uint8_t reqBuf[64];
        uint16_t reqLen = 0U;
        if (ucCanTpGetMessage(reqBuf, sizeof(reqBuf), &reqLen) == 1U)
        {
            uint8_t respBuf[64];
            uint16_t respLen = (uint16_t)sizeof(respBuf);
			uint8_t ucNrc;
			
			//调用UDS 函数，并发送响应
			ucNrc = ucBootHandleUdsService(reqBuf[0], reqBuf, reqLen, respBuf, &respLen);

			if (ucNrc == 0U)
			{
				if (respLen > 0U)
				{
					(void)ucCanTpTransmit(CAN_ID_DIAG_RESP, respBuf, respLen);
				}
			}
			else
			{
				respBuf[0] = 0x7FU;
				respBuf[1] = reqBuf[0];
				respBuf[2] = ucNrc;
				(void)ucCanTpTransmit(CAN_ID_DIAG_RESP, respBuf, 3U);
			}
					
            
        }
		
		// 如果业务层请求了复位，等响应发出后再复位
        if (ucBootIsResetRequested() == 1U)
        {
            // 等待 CAN 发送完成；单帧 8 字节在 500kbps 下远小于 50ms
            HAL_Delay(50U);

            // 执行系统复位，重新从 Bootloader 启动
            NVIC_SystemReset();
        }
		
		// --- 第三步：判断是否要留在 Bootloader ---
        // 如果进了编程会话就留在Bootloader
        if (ucBootIsProgrammingRequested() == 1U)
        {
            continue; 					// 强制不往下走跳转逻辑
        }
        
        // --- 第四步：1 秒等待机制 ---
        // 如果还没检查过跳转，且当前时间 - 上电时间 >= BOOT_WAIT_MS (1000ms)
        if ((is_jump_checked == 0U) && (HAL_GetTick() - start_tick >= BOOT_WAIT_MS))
        {
            is_jump_checked = 1U;
            vBootJumpToApp(); 			// 如果 App 合法就跳走；不合法就会 return 回来，继续 while
        }
    }
}

// ================== 必备底层支持 ==================

// 由于排除了 stm32f1xx_it.c，必须自己实现 SysTick 中断
void SysTick_Handler(void)
{
    HAL_IncTick();
}

// 时钟配置 
static void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  // 1. 配置 HSE 和 PLL（保证 72MHz 主频）
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_ON;
  RCC_OscInitStruct.HSEPredivValue = RCC_HSE_PREDIV_DIV1;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLMUL = RCC_PLL_MUL9;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  // 2. 配置总线分频（CAN 在 APB1，必须保证 APB1 是 36MHz）
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_2) != HAL_OK)
  {
    Error_Handler();
  } 
}

void Error_Handler(void)
{
  __disable_irq();
  while (1)
  {
  }
}

// 防止链接报错的重定向
#ifdef __GNUC__
int __io_putchar(int ch) { return ch; }
#endif
