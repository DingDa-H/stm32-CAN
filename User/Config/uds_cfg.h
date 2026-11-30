/**
 * @brief 		UDS（ISO-14229）配置层
 * @version 	DingDa-H	
 * @data 		20261130	
 * @note 		存放 UDS 协议相关的宏定义与配置参数
 * @note 		包含服务 ID (SID)、会话类型、否定响应码 (NRC) 及定时器参数
 */

#ifndef __UDS_CFG_H
#define __UDS_CFG_H

#include <stdint.h>

/* ============ UDS 定时参数 ============ */
#define UDS_P2_MS          				50U      // 服务器最大响应时间（50ms）
#define UDS_P2_STAR_MS     				5000U    // 收到 0x78 后的延长响应时间（5000ms）
#define UDS_S3_MS          				5000U    // 会话保持时间（5秒无请求退回默认会话）

/* ============ UDS 服务 ID (SID) ============ */
#define UDS_SID_DIAG_SESSION    		0x10U
#define UDS_SID_ECU_RESET       		0x11U
#define UDS_SID_READ_DATA_BY_ID 		0x22U
#define UDS_SID_SECURITY_ACCESS 		0x27U
#define UDS_SID_TESTER_PRESENT  		0x3EU
#define UDS_SID_NEGATIVE_RESP   		0x7FU

/* ============ UDS 会话类型 ============ */
#define UDS_SESSION_DEFAULT     		0x01U
#define UDS_SESSION_PROGRAMMING 		0x02U
#define UDS_SESSION_EXTENDED    		0x03U

/* ============ NRC 否定响应码 ============ */
#define UDS_NRC_SERVICE_NOT_SUPPORTED   0x11U
#define UDS_NRC_SUB_FUNC_NOT_SUPPORTED  0x12U
#define UDS_NRC_INCORRECT_LENGTH        0x13U
#define UDS_NRC_CONDITIONS_NOT_CORRECT  0x22U
#define UDS_NRC_REQUEST_OUT_OF_RANGE    0x31U
#define UDS_NRC_SECURITY_DENIED         0x33U
#define UDS_NRC_INVALID_KEY             0x35U

#endif
