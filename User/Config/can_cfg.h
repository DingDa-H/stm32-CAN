#ifndef __CAN_CFG_H
#define __CAN_CFG_H

#include <stdint.h>

/* Bus-Off 恢复参数（只读常量，放 Flash） */
extern const uint8_t  CanSMBorCounterL1ToL2;			//恢复等级的阈值
extern const uint32_t CanSMBorTimeL1;					//等级1的等待时间
extern const uint32_t CanSMBorTimeL2;					//等级2的等待时间

extern const uint32_t CanSMBorTimeTxEnsured;			//恢复后的观察时间

/* BusOff 故障快照（esr），用于诊断日志 */
typedef struct
{
    uint32_t ulEsrVal;
    uint8_t  ucTecVal;
    uint8_t  ucLecVal;
} Can_BusOffSnapshotTypeDef;

/* ============ 报文超时监控配置 ============ */
#define CAN_ID_TIMING_MSG        0x0789AB0F    	/* 被监控的周期报文 ID（收发两端共用唯一定义处） */
#define CAN_TIMEOUT_TIMING_MS    300U          	/* 超时阈值（ms）：100ms 周期允许连丢 2 帧，第 3 帧缺失即报 */
#define CAN_TIMEOUT_MONITOR_NUM  2U            	/* 监控表条目数量 */
#define CAN_ID_ADC_MSG           0x400U        	/* ADC 周期上报帧的id（100ms 周期） */
#define CAN_TIMEOUT_ADC_MS       300U          	/* 超时阈值（ms）：100ms 周期允许连丢 2 帧 */

/* 监控只读配置（Flash）；运行期状态留在 can_timeout_mid.c 的 RAM 数组，配置与状态分家 */
typedef struct
{
    uint32_t ulMonitorId;       				/* 需要监控的 CAN ID */
    uint32_t ulTimeoutMs;       				/* 超时阈值（ms） */
} stCanTimeoutConfigTdf;

extern const stCanTimeoutConfigTdf CanTimeoutConfigList[CAN_TIMEOUT_MONITOR_NUM];

/* ============ CAN 接收队列配置 ============ */
#define RX_QUEUE_SIZE            16U            /* 接收环形队列深度（取值范围 2~255，与下标类型一致） */


/* ============  ISO-TP 诊断层专属配置  ============ */
// 这些是给 can_tp_mid.c 用的
#define CAN_ID_DIAG_REQ          0x7E0U        // PC 发给板子的请求 ID	-DIAG代表 Diagnostic，即诊断,PC发板子用的
//REQ (Request) = 请求、诊断

//RESP (Response) = 响应、目标
#define CAN_ID_DIAG_RESP         0x7E8U        // 板子回复 PC 的响应 ID

#define CAN_TP_RX_BUF_SIZE       64U           // 接收重组缓冲区大小（最多收 64 字节）
#define CAN_TP_N_CR_MS           1000U         // 接收连续帧超时 (N_Cr)
#define CAN_TP_N_BS_MS           1000U         // 等待流控帧超时 (N_Bs)
#define CAN_TP_N_CS_MS           1000U		   // 发送连续帧过程中，相邻两帧之间的最大允许发送间隔
#endif /* __CAN_CFG_H */
