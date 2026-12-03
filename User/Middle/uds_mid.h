/**
 * @brief 		UDS（ISO-14229）中间件服务层
 * @version 	DingDa-H	
 * @data 		20261130	
 * @note 		实现 UDS 服务分发、会话管理（S3 定时器）与安全访问控制
 * @note 		独立于具体业务，向下调用 ISO-TP 接口，向上调用 APP 层业务回调
 */
#ifndef __UDS_MID_H
#define __UDS_MID_H

#include <stdint.h>

/**
 * @brief  UDS 模块初始化
 */
void vUdsInit(void);

/**
 * @brief  UDS 周期任务（处理 S3 超时等）
 * @note   放在主循环 vtask 中调用
 */
void vUdsMainFunction(void);

uint8_t ucUdsGetSession(void);
void vUdsSetSession(uint8_t ucSession);

uint8_t ucUdsGetSeedRequested(void);
uint16_t ucUdsGetCurrentSeed(void);
uint8_t ucUdsGetSecurityLevel(void);
void vUdsSetSeedRequested(uint8_t SeedRequested);
void vUdsSetSecurityLevel(uint8_t SecurityLevel);
void vUdsSetCurrentSeed(uint16_t CurrentSeed);

void vUdsSetLockoutTimestamp(uint32_t timestamp);
uint32_t ulUdsGetLockoutTimestamp(void);
void vUdsSetFailedAttempts(uint8_t attempts);
uint8_t ucUdsGetFailedAttempts(void);
#endif
