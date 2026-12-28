/**
 * @brief 		can应用层
 * @version 	DingDa-H	
 * @data 		20261109	
 * @note 		优化分层架构，使其尽量符合AUTOSAR思想
 * @note 		专门处理can对应的业务
 */
 
#ifndef __CAN_APP_H
#define __CAN_APP_H

#include "project.h"

/**
 * @brief   CAN 应用层初始化
 * @note    负责计算滤波参数并调用驱动层进行硬件初始化
 */
void vCanAppInit(void);

/**
 * @brief   发送板业务任务
 * @note    处理定时发送、触发发送、请求应答等逻辑
 */
void vCanAppSenderTask(void);

/**
 * @brief   接收板业务任务
 * @note    处理接收报文解析、分发到 OLED 显示的逻辑
 */
void vCanAppReceiverTask(void);


/*
 * 发送板升级状态枚举，非阻塞轮询实现，不能阻塞
 * 状态流转：IDLE → SEND_10_02 → WAIT_50 → SEND_27_01 → WAIT_6701
 * SEND_27_02 → WAIT_6702 → SEND_31 → WAIT_71 → SEND_34 → WAIT_74
 * SEND_36块循环 → WAIT_76 → SEND_37 → WAIT_77 → DELAY_AFTER_77 → SEND_11_01 → IDLE
 * 任意收到NRC否定响应 → 直接切到UPG_ERROR状态，停止升级，OLED打印错误码
 * SEND状态有发送重试超时，WAIT状态有响应超时，防止一直等待
 */
typedef enum
{	// `UPG`：升级流程状态		升级指：固件升级
    UPG_IDLE,
    UPG_SEND_10_02,		
    UPG_WAIT_50,				// 等待接收板回复50 02，超时时间见UPG_RESP_TIMEOUT_MS（1000ms）
    UPG_SEND_27_01,
    UPG_WAIT_6701,
    UPG_SEND_27_02,
    UPG_WAIT_6702,
    UPG_SEND_31,
    UPG_WAIT_71,
    UPG_SEND_34,
    UPG_WAIT_74,
    UPG_SEND_36,
    UPG_WAIT_76,
    UPG_SEND_37,
    UPG_WAIT_77,
    UPG_DELAY_AFTER_77,
    UPG_SEND_11_01,
    UPG_ERROR,
}emUpgradeStateTdf;

void vSenderUpgradeTask(void);

#endif
