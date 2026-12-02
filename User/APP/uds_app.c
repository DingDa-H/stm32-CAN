#include "uds_app.h"
#include "uds_cfg.h"
#include "uds_mid.h"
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
		case UDS_SID_DIAG_SESSION: // 0x10 服务
            // 1. 长度校验：必须是 2 字节 (SID + 子功能)
            if (usReqLen != 2U)
            {
                return vUdsBuildNegativeResponse(ucSid, UDS_NRC_INCORRECT_LENGTH, pucRespData, usRespMaxLen);
            }
			// 提取子功能、& 0x7F是为了忽略抑制肯定响应位 0x80
            uint8_t subFunc = pucReqData[1] & 0x7F;

           
			//判断是什么子功能
			if (subFunc == UDS_SESSION_DEFAULT || 
				subFunc == UDS_SESSION_PROGRAMMING || 
				subFunc == UDS_SESSION_EXTENDED)
			{
				vUdsSetSession(subFunc);
			}
			//不符合上述则子功能不支持
			else
			{
				return vUdsBuildNegativeResponse(ucSid, UDS_NRC_SUB_FUNC_NOT_SUPPORTED, pucRespData, usRespMaxLen);
			}
			
			// 抑制肯定响应位校验：如果是 0x80，则不回复
            if ((pucReqData[1] & 0x80U) != 0U)
            {
                return 0U; // 不发送响应
            }
            // 组装肯定响应 (长度 6)
            if (usRespMaxLen >= 6U)
            {
                pucRespData[0] = (uint8_t)(ucSid + 0x40U); 	// 0x50
                pucRespData[1] = subFunc;                	// 子功能 (0x01/0x02/0x03)
                pucRespData[2] = 0x00;                     	// P2 高字节
                pucRespData[3] = 0x32;                     	// P2 低字节 (50ms)
                pucRespData[4] = 0x01;                     	// P2* 高字节
                pucRespData[5] = 0xF4;                     	// P2* 低字节 (5000ms)
                return 6U;
            }
            break;
		case UDS_SID_READ_DATA_BY_ID: // 0x22 服务
        {
            // 1. 长度校验：必须是 3 字节 (SID + DID_H + DID_L)
            if (usReqLen != 3U)
            {
                return vUdsBuildNegativeResponse(ucSid, UDS_NRC_INCORRECT_LENGTH, pucRespData, usRespMaxLen);
            }

            // 2. 提取 DID
            uint16_t usDid = ((uint16_t)pucReqData[1] << 8) | pucReqData[2];

            // 3. 填充肯定响应的前三个字节
            pucRespData[0] = (uint8_t)(ucSid + 0x40U); // 0x62
            pucRespData[1] = pucReqData[1];
            pucRespData[2] = pucReqData[2];
            
            uint16_t usDataLen = 0U;

            // 4. 根据 DID 查找数据
            switch (usDid)
            {
                case UDS_DID_VIN:
                {
                    // 模拟一个 17 字节的 VIN 码
                     const uint8_t c_aucVin[17] = {
                        'L', 'S', 'V', '1', '2', '3', '4', '5', '6', '7', 
                        '8', '9', '0', 'A', 'B', 'C', 'D' // 你原来的 'E' 被挤掉了，请换成你需要的第 17 个字符
                    };
					 // 判断 usRespMaxLen 是否足够大 (3 + 17 = 20)。
					 if (usRespMaxLen >= 20U)
					 {
						 // 用 for 循环把 c_aucVin 拷贝到 &pucRespData[3] 的位置，usDataLen = 17。
						 for (uint16_t i = 0U; i < 17U; i++)
						 {
							 pucRespData[i + 3U] = c_aucVin[i];
							 usDataLen++;
						 }
					 }                    
                    break;
                }
                case UDS_DID_SOFTWARE_VER:
                {
                    // 模拟一个 10 字节的软件版本
                    const uint8_t c_aucSwVer[10] = {
                        'V', '1', '.', '0', '.', '0', '.', '0', '0', '1'
                    };
					// 判断 usRespMaxLen 是否足够大 (3 + 10 = 13)。
					if (usRespMaxLen >= 13U)
					 {
						 // 用 for 循环把 c_aucVin 拷贝到 &pucRespData[3] 的位置，usDataLen = 17。
						 for (uint16_t i = 0U; i < 10U; i++)
						 {
							 pucRespData[i + 3U] = c_aucSwVer[i];
							 usDataLen++;
						 }
					 }
                    
                    break;
                }
                case UDS_DID_SESSION:
                {
                    // 读取当前会话状态 (1字节)
                    // 如果够大，把 ucUdsGetSession() 的返回值放入 pucRespData[3]，usDataLen = 1。
					// 判断 usRespMaxLen 是否足够大 (3 + 1 = 4)。
					if (usRespMaxLen >= 4U)
					 {
						 pucRespData[3] = ucUdsGetSession();
						 usDataLen = 1U;
					 }
                    break;
                }
                default:
                    // DID 不支持
                    return vUdsBuildNegativeResponse(ucSid, UDS_NRC_REQUEST_OUT_OF_RANGE, pucRespData, usRespMaxLen);
            }

            // 5. 如果成功拷贝了数据，返回总长度 (头 3 字节 + 数据长度)
            if (usDataLen > 0U)
            {
                return (uint16_t)(3U + usDataLen);
            }
            break;
        }
        default:
            return vUdsBuildNegativeResponse(ucSid, UDS_NRC_SERVICE_NOT_SUPPORTED, pucRespData, usRespMaxLen);
    }
    
    return 0U;
}
