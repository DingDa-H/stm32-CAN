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
#define UDS_P2_MS          							50U      	// 服务器最大响应时间（50ms）
#define UDS_P2_STAR_MS     							5000U    	// 收到 0x78 后的延长响应时间（5000ms）
#define UDS_S3_MS          							5000U    	// 会话保持时间（5秒无请求退回默认会话）

/* ============ UDS 服务 ID (SID) ============ */
#define UDS_SID_DIAG_SESSION    					0x10U	 	// 会话控制
#define UDS_SID_ECU_RESET       					0x11U
#define UDS_SID_READ_DATA_BY_ID 					0x22U	 	// 按标识符读数据
#define UDS_SID_SECURITY_ACCESS 					0x27U
#define UDS_SID_TESTER_PRESENT  					0x3EU	 	// 维持诊断会话 + 保持安全解锁状态，防止超时自动退回默认会话。
#define UDS_SID_NEGATIVE_RESP   					0x7FU
#define UDS_SID_WRITE_DATA_BY_ID					0x2EU   	// 0x2E 服务

/* ============ UDS 会话类型 ============ */
#define UDS_SESSION_DEFAULT     					0x01U
#define UDS_SESSION_PROGRAMMING 					0x02U
#define UDS_SESSION_EXTENDED    					0x03U

/* ============ NRC 否定响应码 ============ */
#define UDS_NRC_SERVICE_NOT_SUPPORTED   			0x11U  		// 不支持该服务（SID不存在）
#define UDS_NRC_SUB_FUNC_NOT_SUPPORTED  			0x12U  		// 不支持该子功能
#define UDS_NRC_INCORRECT_LENGTH        			0x13U  		// 报文长度错误、格式长度不匹配
#define UDS_NRC_CONDITIONS_NOT_CORRECT  			0x22U  		// 条件不满足（会话不对、状态不允许）
#define UDS_NRC_REQUEST_OUT_OF_RANGE    			0x31U  		// 请求超出范围（DID不存在、RID不存在）
#define UDS_NRC_SECURITY_DENIED         			0x33U  		// 安全访问拒绝，未解锁
#define UDS_NRC_INVALID_KEY             			0x35U  		// 密钥无效，密钥校验失败
#define UDS_NRC_RESPONSE_TOO_LONG       			0x14U		// 响应过长
#define UDS_NRC_RESPONSE_PENDING 					0x78U   	// 响应待处理（后续继续请求结果）
#define UDS_NRC_REQUIRED_TIME_DELAY     			0x37U   	// 延时未到
#define UDS_NRC_EXCEED_NUM_OF_ATTEMPTS  			0x36U   	// 尝试次数超限
#define UDS_NRC_REQUEST_SEQUENCE_ERROR 				0x24U   	// 请求序列错误，消息顺序不对


/* ============ 常用数据标识符 (DID) ============ */
#define UDS_DID_VIN             					0xF190U   	// 车辆识别码 (17字节)
#define UDS_DID_SOFTWARE_VER    					0xF189U   	// 软件版本号 (比如 10字节)
#define UDS_DID_SESSION         					0xF186U   	// 当前激活的会话状态 (1字节)
#define UDS_DID_CUSTOM_DATA     					0xF1A0U 	// 我们自定义一个可写的DID，用来测试写入

/* ============ 0x27 安全访问配置 ============ */
#define UDS_SEC_MAX_ATTEMPTS    				 	3U       	// 最大尝试失败次数
#define UDS_SEC_LOCKOUT_DELAY_MS 					10000U   	// 锁定延时 (10秒)
#endif
