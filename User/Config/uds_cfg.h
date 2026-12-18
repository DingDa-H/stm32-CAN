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
#define UDS_P2_MS          							50U      		// 服务器最大响应时间（50ms）
#define UDS_P2_STAR_MS     							5000U    		// 收到 0x78 后的延长响应时间（5000ms）
#define UDS_S3_MS          							5000U    		// 会话保持时间（5秒无请求退回默认会话）
	
/* ============ UDS 服务 ID (SID) ============ */	
#define UDS_SID_DIAG_SESSION    					0x10U	 		// 会话控制
#define UDS_SID_READ_DATA_BY_ID 					0x22U	 		// 按标识符读数据
#define UDS_SID_SECURITY_ACCESS 					0x27U	
#define UDS_SID_TESTER_PRESENT  					0x3EU	 		// 维持诊断会话 + 保持安全解锁状态，防止超时自动退回默认会话。
#define UDS_SID_NEGATIVE_RESP   					0x7FU	
#define UDS_SID_WRITE_DATA_BY_ID					0x2EU   		// 0x2E 服务
#define UDS_SID_ECU_RESET							0x11U			// 复位 服务
#define UDS_SID_ROUTINE_CONTROL              		0x31U   		// UDS 服务：例程控制（RoutineControl），用于启动/停止/查询自定义例程，如擦除、自检、版本校验等
#define UDS_SID_REQUEST_DOWNLOAD      				0x34U			// 请求下载
#define UDS_SID_TRANSFER_DATA         				0x36U			// 传输数据服务
#define UDS_SID_REQUEST_TRANSFER_EXIT 				0x37U			// 请求退出下载


/* ============ UDS 会话类型 ============ */	
#define UDS_SESSION_DEFAULT     					0x01U	
#define UDS_SESSION_PROGRAMMING 					0x02U	
#define UDS_SESSION_EXTENDED    					0x03U	


// 会话掩码定义 (为了方便理解)
#define SESSION_MASK_DEFAULT    					(1U << 0) 		// 默认会话
#define SESSION_MASK_PROG       					(1U << 1) 		// 编程会话
#define SESSION_MASK_EXT        					(1U << 2) 		// 扩展会话
#define SESSION_MASK_ALL        					(0x07U)   		// 全部三个会话都允许

/* ============ NRC 否定响应码 ============ */	
#define UDS_NRC_SERVICE_NOT_SUPPORTED   			0x11U  			// 不支持该服务（SID不存在）
#define UDS_NRC_SUB_FUNC_NOT_SUPPORTED  			0x12U  			// 不支持该子功能
#define UDS_NRC_INCORRECT_LENGTH        			0x13U  			// 报文长度错误、格式长度不匹配
#define UDS_NRC_CONDITIONS_NOT_CORRECT  			0x22U  			// 条件不满足（会话不对、状态不允许）
#define UDS_NRC_REQUEST_OUT_OF_RANGE    			0x31U  			// 请求超出范围（DID不存在、RID不存在）
#define UDS_NRC_SECURITY_DENIED         			0x33U  			// 安全访问拒绝，未解锁
#define UDS_NRC_INVALID_KEY             			0x35U  			// 密钥无效，密钥校验失败
#define UDS_NRC_RESPONSE_TOO_LONG       			0x14U			// 响应过长/空间不足
#define UDS_NRC_RESPONSE_PENDING 					0x78U   		// 响应待处理（后续继续请求结果）
#define UDS_NRC_REQUIRED_TIME_DELAY     			0x37U   		// 延时未到
#define UDS_NRC_EXCEED_NUM_OF_ATTEMPTS  			0x36U   		// 尝试次数超限
#define UDS_NRC_REQUEST_SEQUENCE_ERROR 				0x24U   		// 请求序列错误，消息顺序不对
#define UDS_NRC_GENERAL_PROGRAMMING_FAILURE			0x72U			// 通用编程失败,刷写、Flash 操作（擦除、写入）的时候出错
#define UDS_NRC_WRONG_BLOCK_SEQUENCE_COUNTER 		0x73U   		// 否定响应码：块序号错误，传输数据块时序号不连续、跳号、重复


/* ============ 常用数据标识符 (DID) ============ */
#define UDS_DID_VIN             					0xF190U   		// 车辆识别码 (17字节)
#define UDS_DID_SOFTWARE_VER    					0xF189U   		// 软件版本号 (比如 10字节)
#define UDS_DID_SESSION         					0xF186U   		// 当前激活的会话状态 (1字节)
#define UDS_DID_CUSTOM_DATA     					0xF1A0U 		// 我们自定义一个可写的DID，用来测试写入
	
/* ============ 0x27 安全访问配置 ============ */	
#define UDS_SEC_MAX_ATTEMPTS    				 	3U       		// 最大尝试失败次数
#define UDS_SEC_LOCKOUT_DELAY_MS 					10000U   		// 锁定延时 (10秒)

/* 服务属性掩码 */
#define UDS_ATTR_SUPPORT_SUPPRESS 					0x01U 			// 在表里写这个常量表示 ：该服务支持抑制肯定响应
/**
 * @brief UDS DID 表条目结构体
 * 用于管理每一个 DID 的基础信息 + 读写回调
 */
typedef struct
{
    uint16_t usDid;              	/* DID 编号，2 字节 */
    uint8_t  ucReadLen;          	/* 默认读长度（固定长度DID可用） */
    uint8_t  ucWriteLen;         	/* 默认写长度（固定长度DID可用） */
    uint8_t  ucSessionMask;      	/* 会话掩码：允许哪些会话访问该DID，bit位对应会话 */
    uint8_t  ucSecurityLevel;    	/* 安全等级：访问该DID需要到达的安全等级，0=不需要安全访问 */

    /**
     * @brief DID 读回调函数指针（对应服务 0x22）
     * @param pucBuf      存放读出数据的缓存
     * @param usMaxLen    缓存最大可用长度，防止溢出
     * @return            实际读出的数据字节数；返回 0 表示读取失败
     */
    uint16_t (*pfnRead)(uint8_t *pucBuf, uint16_t usMaxLen);

    /**
     * @brief DID 写回调函数指针（对应服务 0x2E）
     * @param pucData     待写入的数据，const 保证源数据只读
     * @param usLen       待写入数据的长度
     * @return            0：写入成功；非0：返回UDS NRC负响应码
     */
    uint8_t  (*pfnWrite)(const uint8_t *pucData, uint16_t usLen);
} stUdsDidTdf;

/**
 * @brief UDS 服务表条目，表驱动用
 */
typedef struct
{
    uint8_t ucSid;                  /* 服务ID，如 0x10、0x22 */
    uint8_t ucSvcAttr;              /* 服务属性：是否有子功能、是否支持抑制肯定响应等标记 */
    uint8_t ucSessionMask;          /* 允许的会话掩码 */
    uint8_t ucSecurityLevel;        /* 需要的安全等级 */
    /**
	* @brief UDS服务处理回调函数指针
	* @param pucReq       指向接收的诊断请求报文缓冲区（const，只读请求数据）
	* @param usReqLen     请求报文有效数据长度
	* @param pucResp      指向回复报文输出缓冲区，用于填充肯定/否定响应
	* @param pusRespLen   输入输出参数：入参是响应缓存最大长度；函数返回时更新为实际响应长度
	* @return 一般约定：返回UDS NRC，0代表正常可以发送肯定响应；非0为负响应错误码
	*/
	uint8_t (*pfnSvcHandler)(const uint8_t *pucReq, uint16_t usReqLen,
							uint8_t *pucResp, uint16_t *pusRespLen);
}
stUdsServiceTdf;


#endif
