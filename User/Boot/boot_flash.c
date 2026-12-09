/**
 * @brief 		Flash 硬件驱动层实现
 * @version 	DingDa-H
 * @data 		20261208
 * @note 		处理半字（16位）对齐、奇数长度补齐、地址校验等底层逻辑
 * @note 		只依赖 STM32 HAL 库，不包含任何 UDS 或 Bootloader 业务逻辑
 */

#include "boot_flash.h"
#include "stm32f1xx_hal.h"

/**
 * @brief 解锁 Flash 读写保护
 * @retval 0: 成功, 1: 失败
 */
uint8_t ucBootFlashUnlock(void)
{
    return HAL_FLASH_Unlock();
}

/**
 * @brief 锁定 Flash
 */
void vBootFlashLock(void)
{
    HAL_FLASH_Lock();
}

/**
 * @brief 擦除指定地址所在的一页 (1KB)
 * @param ulAddr 目标页内的任意地址
 * @retval 0: 成功, 1: 失败
 */
uint8_t ucBootFlashErasePage(uint32_t ulAddr)
{
	// 1. 地址范围校验：必须在 Flash 范围内，且是 1KB 页对齐 (防止擦除半个页)
    if ((ulAddr < BOOT_FLASH_START_ADDR) || (ulAddr > BOOT_FLASH_END_ADDR)) return 1U;
    if ((ulAddr & 0x3FFU) != 0U) return 1U; // 0x3FF = 1023, 确保低 10 位为 0 (1KB 对齐)
    
    // 2. 结构体清零初始化，防止随机脏数据
    FLASH_EraseInitTypeDef EraseInitStruct = {0};
	
    uint32_t PageError = 0;
    
    // 1. 配置擦除参数
    EraseInitStruct.TypeErase   = FLASH_TYPEERASE_PAGES;	// 擦除模式：当前按页（Page）擦除
	EraseInitStruct.Banks       = FLASH_BANK_1; 			// `Banks`：选择要操作的 Flash 存储块
    EraseInitStruct.PageAddress = ulAddr;       			// 起始地址
    EraseInitStruct.NbPages     = 1;            			// 擦除 1 页 (1KB)
    
    // 2. 调用 HAL_FLASHEx_Erase（Flash 擦除执行函数），判断返回值
	// 第二个参数 `&PageError`：输出参数，是一个变量地址。如果擦除过程某一页失败，它会保存**出错那一页的地址**
    if(HAL_FLASHEx_Erase(&EraseInitStruct, &PageError) == 0U)
	{
		// 成功
		return 0U;
	}
	else return 1U;
}

/**
 * @brief 写入半字（16位）
 * @param ulAddr 目标地址 (必须是偶数)
 * @param usData 要写入的 16 位数据
 * @retval 0: 成功, 1: 失败
 */
uint8_t ucBootFlashWriteHalfWord(uint32_t ulAddr, uint16_t usData)
{
	// 地址范围校验与偶数对齐校验
    if ((ulAddr < BOOT_FLASH_START_ADDR) || (ulAddr > BOOT_FLASH_END_ADDR)) return 1U;
    if ((ulAddr & 0x01U) != 0U) return 1U; // 必须是偶数地址
	
    // 判断是否等于 HAL_OK       = 0x00U,
    if(HAL_FLASH_Program(FLASH_TYPEPROGRAM_HALFWORD, ulAddr, usData) == 0U)
	{
		return 0U;
	}
	else return 1U;
}

/**
 * @brief  向Flash指定地址写入一段缓冲区数据
 * @param  ulAddr 目标地址 (必须是偶数)
 * @param  pucData    源数据缓冲区指针，存放 待写入的数据
 * @param  usLen      待写入数据的有效字节总长度
 * @note   该芯片Flash编程最小单位为半字(16bit)，无法单独写入单个字节
 * @note   若usLen为奇数：末尾剩余1个有效字节时，自动补 0xFF 凑成半字（0xFFFF）再写入
 * @note   补齐会额外占用1字节Flash空间，读取数据时必须使用原始usLen，不能按半字个数读取
 * @note   调用前需要先完成Flash解锁、目标区域擦除；写入完成后建议上锁
 * @retval 0: 成功, 1: 失败
 */
uint8_t ucBootFlashWriteBuffer(uint32_t ulAddr, const uint8_t *pucData, uint16_t usLen)
{
	// 防御性检查：空指针和偶数对齐
    if (pucData == NULL) return 1U;
    if ((ulAddr & 0x01U) != 0U) return 1U;
	
	// 【整体范围预检】先校验起始地址，再做长度减法，防止无符号下溢
    if ((ulAddr < BOOT_FLASH_START_ADDR) || (ulAddr > BOOT_FLASH_END_ADDR)) return 1U;
    
	// 计算补齐后的实际写入长度，防止剩余空间不足
	// （如果是奇数，补齐到偶数）--{ & ~1U：清除最低位，强制变成偶数
    uint32_t ulWriteLen = ((uint32_t)usLen + 1U) & ~1U;
    // 防止 ulAddr + ulWriteLen 越界
    if (ulWriteLen > (BOOT_FLASH_END_ADDR - ulAddr + 1U)) return 1U;
	
    uint16_t i = 0;
    
    // 1. 按半字 (2 字节) 循环写入
	// usLen & 0xFFFE**把 usLen 最低位清 0**，得到小于等于 usLen 的最大偶数。
    for (i = 0; i < (usLen & 0xFFFE); i += 2) 			
    {
		//把两个连续字节拼成一个 16 位半字：
        uint16_t usData = pucData[i] | (pucData[i+1] << 8);
		
        if (ucBootFlashWriteHalfWord(ulAddr + i, usData) != 0) 
        {
            return 1; // 失败
        }
    }
    
    // 2. 处理奇数情况（如果长度是奇数，还剩最后一个字节）
    if (usLen & 0x01) 
    {
        // i 此时的值正好是最后一个字节的索引（比如长度为5，i循环完是4\因为索引是从0开始的，并且i是在for循环外定义的）
        // 将最后一个字节作为低8位，高8位补 0xFF 凑成半字
        uint16_t usData = pucData[i] | 0xFF00U; //pucData[i]只有8位的长度
        
        if (ucBootFlashWriteHalfWord(ulAddr + i, usData) != 0U) 
        {
            return 1U;
        }
    }
    
    return 0;
}
/**
 * @brief  从指定的 Flash 地址读取数据
 * @param  ulAddr  目标起始地址（必须位于合法 Flash 范围内）
 * @param  pucData 接收数据的缓冲区指针
 * @param  usLen   需要读取的数据字节长度
 * @retval 0: 成功, 1: 失败（空指针或地址越界）
 * @note   STM32 的 Flash 在内存中采用统一编址，因此可通过 volatile 指针直接读取
 */
uint8_t ucBootFlashRead(uint32_t ulAddr, uint8_t *pucData, uint16_t usLen)
{
    if (pucData == NULL) return 1U;
    if ((ulAddr < BOOT_FLASH_START_ADDR) || (ulAddr > BOOT_FLASH_END_ADDR)) return 1U;
    
	// 校验长度上界
	if (usLen > (BOOT_FLASH_END_ADDR - ulAddr + 1U)) return 1U;
    // Flash 在 STM32 内存映射中，直接像访问普通内存一样读取即可
    for (uint16_t i = 0; i < usLen; i++)
    {
		//Flash 属于存储器外设，加 `volatile` 可以防止编译器优化把读操作给优化没了。
        pucData[i] = *(volatile uint8_t*)(ulAddr + i);
    }
    return 0U;
}

/**
 * @brief  校验指定的 Flash 区域数据与源缓冲区是否完全一致
 * @param  ulAddr  校验起始地址（必须位于合法 Flash 范围内）
 * @param  pucData 待比对的源数据缓冲区指针
 * @param  usLen   需要比对的数据字节长度
 * @retval 0: 数据完全一致, 1: 数据存在差异或参数错误
 * @note   逐字节进行比对，一旦发现不匹配立即返回，适用于烧录后的完整性验证
 */
uint8_t ucBootFlashVerify(uint32_t ulAddr, const uint8_t *pucData, uint16_t usLen)
{
    if (pucData == NULL) return 1U;
    
	// 校验长度上界
	if ((ulAddr < BOOT_FLASH_START_ADDR) || (ulAddr > BOOT_FLASH_END_ADDR)) return 1U;
	if (usLen > (BOOT_FLASH_END_ADDR - ulAddr + 1U)) return 1U;
	
    for (uint16_t i = 0; i < usLen; i++)
    {
        uint8_t ucFlashData = *(volatile uint8_t*)(ulAddr + i);
        if (ucFlashData != pucData[i])
        {
            return 1U; // 遇到不一致，直接返回
        }
    }
    return 0U; // 全部一致
}
