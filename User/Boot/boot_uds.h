/**
 * @brief 		UDS 状态机
 * @version 	DingDa-H	
 * @data 		20261214	
 * @note 		实现极简版 UDS 状态机 boot_uds.c
 * @note 		用于实现Bootloader专属的极简 UDS 响应逻辑
 */
 
#ifndef __BOOT_UDS_H
#define __BOOT_UDS_H

#include <stdint.h>

/**
 * @brief   Bootloader的检查函数
 * @note    用于检查是不是进了编程会话
 */
uint8_t ucBootIsProgrammingRequested(void);

/**
 * @brief   服务分发
 * @retval  返回 UDS 否定响应码 (NRC)：0U 表示处理成功并生成肯定响应；非 0U 表示失败对应的 NRC 错误码
 */
uint8_t ucBootHandleUdsService(uint8_t ucSid, const uint8_t *pucReq, uint16_t usReqLen, uint8_t *pucResp, uint16_t *pusRespLen);
/**
 * @brief   查询是否收到 0x11 复位请求
 * @retval  1U 表示已请求复位；0U 表示无复位请求
 */
uint8_t ucBootIsResetRequested(void);

void vBootUdsInit(void);

uint8_t ucBootIsSecurityUnlocked(void);

#endif

