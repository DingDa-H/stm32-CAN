/**
 * @brief 		Flash 硬件驱动层实现
 * @version 	DingDa-H
 * @data 		20261208
 * @note 		处理半字（16位）对齐、奇数长度补齐、地址校验等底层逻辑
 * @note 		只依赖 STM32 HAL 库，不包含任何 UDS 或 Bootloader 业务逻辑
 */

#ifndef __BOOT_FLASH_H
#define __BOOT_FLASH_H

#include <stdint.h>

/* ============ Flash 硬件物理边界 ============ */
#define BOOT_FLASH_START_ADDR  0x08000000U
#define BOOT_FLASH_END_ADDR    0x0800FFFFU

/* ================== 辅助检查宏 ================== */
// 检查 Flash 是否处于锁定状态 (FLASH_CR 的 LOCK 位为 1 表示已锁定)
#define IS_FLASH_LOCKED()   (((FLASH->CR) & FLASH_CR_LOCK) != 0U)


// 测试地址先用最后一页（1KB），防止破坏你现在的 App
#define TEST_FLASH_ADDR       0x0800FC00U

uint8_t ucBootFlashUnlock(void);
void vBootFlashLock(void);
uint8_t ucBootFlashErasePage(uint32_t ulAddr);
uint8_t ucBootFlashWriteHalfWord(uint32_t ulAddr, uint16_t usData);
uint8_t ucBootFlashWriteBuffer(uint32_t ulAddr, const uint8_t *pucData, uint16_t usLen);

uint8_t ucBootFlashRead(uint32_t ulAddr, uint8_t *pucData, uint16_t usLen);
uint8_t ucBootFlashVerify(uint32_t ulAddr, const uint8_t *pucData, uint16_t usLen);
#endif
