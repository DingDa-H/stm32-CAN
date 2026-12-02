
#include "uds_mid.h"
#include "can_tp_mid.h"
#include "uds_cfg.h"
#include "uds_app.h"
#include "stm32f1xx_hal.h"

// 当前会话状态（默认会话）
static uint8_t s_ucCurrentSession = UDS_SESSION_DEFAULT;
// S3 定时器时间戳
static uint32_t s_ulS3Timestamp = 0U;

/**
 * @brief  UDS 模块初始化
 */
void vUdsInit(void)
{
    s_ucCurrentSession = UDS_SESSION_DEFAULT;
    s_ulS3Timestamp = 0U;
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
}