#include "stm32f1xx_hal.h"
#include "project.h"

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
    
    // 稍等片刻，检查 App 是否有效并跳转
    HAL_Delay(10); 
    vBootJumpToApp();

    // 如果代码能走到这里，说明没有合法的 App，死循环等待刷写
    while (1)
    {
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
