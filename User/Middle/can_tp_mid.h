/**
 * @brief 		ISO-TP（ISO-15765）
 * @version 	DingDa-H	
 * @data 		20261124	
 * @note 		UDS诊断需要的网络层传输协议
 * @note 		专门处理大量can数据（正常can最多发送8个字节）
 */
 #ifndef __CAN_TP_MID_H
#define __CAN_TP_MID_H

#include <stdint.h>
#include "can_device.h"             // 为了使用 stCanRxFrameTdf 结构体
#include "can_cfg.h"                // 诊断 ID 和超时参数

/**
 * @brief   ISO-TP 接收状态机枚举
 */
typedef enum {
    emTpRxIdle = 0,         // 空闲，等待首帧或单帧
    emTpRxWaitCF,           // 已收到首帧，正在等待连续帧(CF)
} emIsoTpRxState;

/**
 * @brief   ISO-TP 发送状态机枚举
 */
typedef enum {
    emTpTxIdle = 0,         // 空闲，等待发送请求
    emTpTxWaitFC,           // 已发送首帧（FF），等待流控帧（FC）
    emTpTxSendCF            // 已收到允许发送的流控帧，正在发送连续帧（CF）
} emIsoTpTxState;

/**
 * @brief   将接收到的底层 CAN 帧喂给 ISO-TP 状态机
 * @param   pstFrame 底层取出的完整 CAN 帧指针
 * @note    当应用层发现 ID 为 0x7E0 时调用
 * @note    Indication这是网络协议栈里的专有名词，意思是“指示”或“通知”
 */
void vCanTpRxIndication(const stCanRxFrameTdf *pstFrame);

/**
 * @brief   ISO-TP 周期任务
 * @note    放在主循环 vtask 中，用于处理 N_Cr 超时
 */
void vCanTpMainFunction(void);

/**
 * @brief   应用层发送长数据接口
 * @param   ulTxId  目标 CAN ID (请求用 0x7E0，响应用 0x7E8)
 * @param   pucData 要发送的数据首地址
 * @param   usLen   数据长度
 */
uint8_t ucCanTpTransmit(uint32_t ulTxId, const uint8_t *pucData, uint16_t usLen);

/**
 * @brief   应用层获取接收到的完整数据
 * @param   pucBuf   接收数据的缓冲区
 * @param   usMaxLen 调用方缓冲区容量（字节），必须不小于实际报文长度
 * @param   pusLen   返回实际接收到的数据长度
 * @retval  1U 表示成功取到完整数据，0U 表示当前没有完整数据、参数错误或缓冲区不足
 * @note    缓冲区不足时丢弃当前完整报文，调用方应保证容量不小于 CAN_TP_RX_BUF_SIZE
 */
uint8_t ucCanTpGetMessage(uint8_t *pucBuf, uint16_t usMaxLen, uint16_t *pusLen);

/**
 * @brief   ISO-TP 模块初始化
 */
void vCanTpInit(void);

/**
 * @brief   ISO-TP 传输中止（用于 Bus-Off 恢复后强制复位状态）
 */
void vCanTpAbort(void);
#endif /* __CAN_TP_MID_H */
