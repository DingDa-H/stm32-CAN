
#include "uds_mid.h"
#include "can_tp_mid.h"
#include "uds_cfg.h"
#include "uds_app.h"
#include "stm32f1xx_hal.h"

// 当前会话状态（默认会话）
static uint8_t s_ucCurrentSession = UDS_SESSION_DEFAULT;
// S3 定时器时间戳
static uint32_t s_ulS3Timestamp 		= 0U;
	
static uint8_t s_ucSecurityLevel 		= 0U; 		// 0=未解锁, 1=已解锁一级
static uint16_t s_usCurrentSeed 		= 0U; 		// 当前下发的种子
static uint8_t s_ucSeedRequested 		= 0U; 		// 是否处于已请求种子、等待密钥的状态

static uint8_t s_ucFailedAttempts 		= 0U;       // 当前已失败次数
static uint32_t s_ulLockoutTimestamp 	= 0U;    	// 锁定开始的时间戳
/**
 * @brief  UDS 模块初始化
 */
void vUdsInit(void)
{
    s_ucCurrentSession = UDS_SESSION_DEFAULT;
    s_ulS3Timestamp = 0U;
	s_ucSecurityLevel = 0U;
	s_usCurrentSeed = 0U;
	s_ucSeedRequested = 0U;
	
	//上电时清空失败次数，并将锁定时间戳设为已过期的状态，防止前 10 秒被误锁
    s_ucFailedAttempts = 0U;
    s_ulLockoutTimestamp = HAL_GetTick() - UDS_SEC_LOCKOUT_DELAY_MS; 
}

/**
 * @brief  UDS 周期任务（处理 S3 超时等）
 * @note   放在主循环 vtask 中调用
 */
void vUdsMainFunction(void)
{
    // 定义接收缓冲和发送缓冲
    uint8_t aucReqBuf[64];
	//**Resp**：Response，**响应**
    uint8_t aucRespBuf[64];
    uint16_t usReqLen = 0U;
    uint16_t usRespLen = 0U;

    // 1. 尝试从 ISO-TP 获取完整请求
    if (ucCanTpGetMessage(aucReqBuf,sizeof(aucReqBuf),&usReqLen) == 1U)
    {
		// 成功取到，刷新 S3 时间戳
        s_ulS3Timestamp = HAL_GetTick();
		
		 // 2. 防御性校验：确保至少有 1 个字节的 SID
        if (usReqLen > 0U) 
        {
            // 3. 提取服务 ID
            uint8_t ucSid = aucReqBuf[0];
            
            // 4. 调用业务层处理，获取响应长度
            usRespLen = ucUdsAppHandleService(ucSid, aucReqBuf, usReqLen, aucRespBuf, sizeof(aucRespBuf));
            
            // 5. 如果业务层成功生成了响应（usRespLen > 0），则发送
            if (usRespLen > 0U)
            {
                if (ucCanTpTransmit(CAN_ID_DIAG_RESP, aucRespBuf, usRespLen) != 0U)
                {
                    // 发送失败处理（如底层 ISO-TP 正忙或硬件邮箱满）
                    // 记录日志即可，不阻塞重试
                }
            }
        }
    }
	// 检查 S3 超时（如果当前不是默认会话，且超时，退回默认会话）
    if((s_ucCurrentSession != UDS_SESSION_DEFAULT) && (HAL_GetTick() - s_ulS3Timestamp > UDS_S3_MS))
	{
		s_ucCurrentSession = UDS_SESSION_DEFAULT;
		s_ucSecurityLevel = 0U;
		s_ucSeedRequested = 0U;
		s_ucFailedAttempts = 0U;
	}
    
}

/**
 * @brief   获取当前 UDS 会话状态
 * @retval  当前会话类型
 */
uint8_t ucUdsGetSession(void)
{
    return s_ucCurrentSession;
}

/**
 * @brief   设置当前 UDS 会话状态
 * @param   ucSession 目标会话类型
 */
void vUdsSetSession(uint8_t ucSession)
{
    s_ucCurrentSession = ucSession;
	s_ucSecurityLevel = 0U;
    s_ucSeedRequested = 0U;
}

/**
 * @brief   设置UDS当前握手种子
 * @param   CurrentSeed 待保存的种子值(2字节)
 */
void vUdsSetCurrentSeed(uint16_t CurrentSeed)
{
    s_usCurrentSeed = CurrentSeed;
}

/**
 * @brief   设置当前 UDS 安全解锁等级
 * @param   SecurityLevel 目标安全等级，0=锁定，1=一级解锁
 */
void vUdsSetSecurityLevel(uint8_t SecurityLevel)
{
    s_ucSecurityLevel = SecurityLevel;
}

/**
 * @brief   设置种子已请求标记
 * @param   SeedRequested 0=空闲，1=已发种子、等待密钥
 */
void vUdsSetSeedRequested(uint8_t SeedRequested)
{
    s_ucSeedRequested = SeedRequested;
}
/**
 * @brief   获取种子已请求标记
 * @param   SeedRequested 0=空闲，1=已发种子、等待密钥
 */
uint8_t ucUdsGetSeedRequested(void)
{
	 return s_ucSeedRequested;
}
/**
 * @brief   获取UDS当前握手种子
 * @param   CurrentSeed 待保存的种子值(2字节)
 */
uint16_t ucUdsGetCurrentSeed(void)
{
	return s_usCurrentSeed;
}
/**
 * @brief   获取当前 UDS 安全解锁等级
 * @param   SecurityLevel 目标安全等级，0=锁定，1=一级解锁
 */
uint8_t ucUdsGetSecurityLevel(void)
{
	return s_ucSecurityLevel;
}
/**
 * @brief   获取失败次数。
 */
uint8_t ucUdsGetFailedAttempts(void)
{
	return s_ucFailedAttempts;
}

/**
 * @brief   设置失败次数。
 */
void vUdsSetFailedAttempts(uint8_t attempts)
{
	s_ucFailedAttempts = attempts;
}

/**
 * @brief   获取锁定时间戳。
 */
uint32_t ulUdsGetLockoutTimestamp(void)
{
	return s_ulLockoutTimestamp;
}

/**
 * @brief   设置锁定时间戳。
 */
void vUdsSetLockoutTimestamp(uint32_t timestamp)
{
	s_ulLockoutTimestamp = timestamp;
}
