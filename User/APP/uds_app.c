#include "uds_app.h"
#include "uds_cfg.h"
#include <string.h>

/**
 * @brief   构造否定响应 (NRC)
 * @retval  返回响应长度 (通常为 3)
 */
static uint16_t vUdsBuildNegativeResponse(uint8_t ucSid, uint8_t ucNrc, uint8_t *pucRespData, uint16_t usRespMaxLen)
{
    if (usRespMaxLen >= 3U)
    {
        pucRespData[0] = UDS_SID_NEGATIVE_RESP;  // 0x7F
        pucRespData[1] = ucSid;
        pucRespData[2] = ucNrc;
        return 3U;
    }
    return 0U;
}

/**
 * @brief   处理 UDS 业务服务分发
 * @param   ucSid       服务 ID
 * @param   pucReqData  请求数据缓冲
 * @param   usReqLen    请求数据长度
 * @param   pucRespData 响应数据缓冲（由业务层填充）
 * @param   usRespMaxLen 响应缓冲的最大长度（防止越界）
 * @retval  返回实际生成的响应长度（正响应或否定响应），如果为 0 则代表不响应
 */
uint16_t ucUdsAppHandleService(uint8_t ucSid, const uint8_t *pucReqData, uint16_t usReqLen, uint8_t *pucRespData, uint16_t usRespMaxLen)
{
	// 防止空指针和长度不足（UDS 请求至少包含 1 字节 SID）
    if (pucReqData == NULL || pucRespData == NULL || usReqLen == 0U) 
    {
        return 0U;
    }

    switch (ucSid)
    {
        case UDS_SID_TESTER_PRESENT: // 0x3E 服务
            // 1. 长度校验：必须是 2 字节 (SID + 子功能)
            if (usReqLen != 2U)
            {
                return vUdsBuildNegativeResponse(ucSid, UDS_NRC_INCORRECT_LENGTH, pucRespData, usRespMaxLen);
            }

            // 2. 子功能校验：只允许 0x00 和 0x80
            if ((pucReqData[1] & 0x7FU) != 0x00U)
            {
                return vUdsBuildNegativeResponse(ucSid, UDS_NRC_SUB_FUNC_NOT_SUPPORTED, pucRespData, usRespMaxLen);
            }

            // 3. 抑制肯定响应位校验：如果是 0x80，则不回复
            if ((pucReqData[1] & 0x80U) != 0U)
            {
                return 0U; // 不发送响应
            }

            // 4. 正常肯定响应
            if (usRespMaxLen >= 2U)
            {
                pucRespData[0] = (uint8_t)(ucSid + 0x40U); // 0x3E + 0x40 = 0x7E
                pucRespData[1] = pucReqData[1];
                return 2U;
            }
            break;

        default:
            return vUdsBuildNegativeResponse(ucSid, UDS_NRC_SERVICE_NOT_SUPPORTED, pucRespData, usRespMaxLen);
    }
    
    return 0U;
}
