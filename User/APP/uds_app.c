#include "uds_app.h"
#include "uds_cfg.h"
#include "uds_mid.h"
#include <string.h>
#include "stm32f1xx_hal.h"

uint8_t g_ucCustomData = 0;			//0x2E服务测试用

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
		{
			// 1. 长度校验：必须是 2 字节 (SID + 子功能)
            if (usReqLen != 2U)
            {
                return vUdsBuildNegativeResponse(ucSid, UDS_NRC_INCORRECT_LENGTH, pucRespData, usRespMaxLen);
            }
			// 提取子功能、& 0x7F是为了忽略抑制肯定响应位 0x80
            uint8_t subFunc = pucReqData[1] & 0x7F;

           if (usRespMaxLen < 6U){return vUdsBuildNegativeResponse(ucSid, UDS_NRC_RESPONSE_TOO_LONG, pucRespData, usRespMaxLen);}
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
            
			pucRespData[0] = (uint8_t)(ucSid + 0x40U); 					// 0x50
			pucRespData[1] = subFunc;                					// 子功能 (0x01/0x02/0x03)
			pucRespData[2] = (uint8_t)(UDS_P2_MS >> 8);					// P2 高字节
			pucRespData[3] = (uint8_t)(UDS_P2_MS & 0xFFU);				// P2 低字节
			//P2* 的单位是 10ms，所以需要把毫秒除以 10
			pucRespData[4] = (uint8_t)((UDS_P2_STAR_MS / 10U) >> 8);	// P2* 高字节
			pucRespData[5] = (uint8_t)((UDS_P2_STAR_MS / 10U) & 0xFFU);	// P2* 低字节

			return 6U;
		}
		case UDS_SID_READ_DATA_BY_ID: // 0x22 服务,当前仅支持单 DID(0x22 标准允许一次请求多个 DID)
        {
            // 1. 长度校验：必须是 3 字节 (SID + DID_H + DID_L)
            if (usReqLen != 3U)
            {
                return vUdsBuildNegativeResponse(ucSid, UDS_NRC_INCORRECT_LENGTH, pucRespData, usRespMaxLen);
            }
			if (usRespMaxLen < 3U)
			{
				return 0U;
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
                        '8', '9', '0', 'A', 'B', 'C', 'D'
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
						 // 用 for 循环把 c_aucSwVer 拷贝到 &pucRespData[3] 的位置，usDataLen = 17。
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
				case UDS_DID_CUSTOM_DATA:
				{
					if (usRespMaxLen >= 4U)
					{
						pucRespData[3] = g_ucCustomData;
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
		case UDS_SID_SECURITY_ACCESS: // 0x27 安全访问 解锁 ECU
		{
			// 1. 长度校验：必须是 >=2 字节 (SID + 子功能)
            if (usReqLen < 2U)
            {
                return vUdsBuildNegativeResponse(ucSid, UDS_NRC_INCORRECT_LENGTH, pucRespData, usRespMaxLen);
            }
			if (usRespMaxLen < 3U)
			{
				return 0U;
			}
			
			// 默认会话不允许安全访问
			if (ucUdsGetSession() == UDS_SESSION_DEFAULT)
			{
				return vUdsBuildNegativeResponse(ucSid, UDS_NRC_CONDITIONS_NOT_CORRECT, pucRespData, usRespMaxLen);
			}
			
			uint8_t ucSubFunc = pucReqData[1] & 0x7FU; // 屏蔽抑制位
			
			
			
			switch (ucSubFunc)
            {
                case 0x01:
                {
					
					 //  检查锁定状态
					if ( (HAL_GetTick() - ulUdsGetLockoutTimestamp()) < UDS_SEC_LOCKOUT_DELAY_MS )
					{
						return vUdsBuildNegativeResponse(ucSid, UDS_NRC_REQUIRED_TIME_DELAY, pucRespData, usRespMaxLen);
					}
					else
					{
						// 只有之前达到过最大尝试次数（说明是真实锁定后解禁），才清零
                        // 如果没有达到最大次数，不能在这里清零，必须保留累计！
                        if (ucUdsGetFailedAttempts() >= UDS_SEC_MAX_ATTEMPTS)
                        {
                            vUdsSetFailedAttempts(0U);
                        }
					}
					
					if (usReqLen != 2U)
					{
						return vUdsBuildNegativeResponse(ucSid, UDS_NRC_INCORRECT_LENGTH, pucRespData, usRespMaxLen);
					}
					
					// 每次重新请求种子，强制回到锁定状态
                    vUdsSetSecurityLevel(0U);
					
					// 使用局部变量计算种子
//                    uint16_t usSeed = (uint16_t)(HAL_GetTick() & 0xFFFFU);
					uint16_t usSeed = 0x1234U;
					if(usSeed == 0U)
					{
						usSeed = 0x1234U;
					}
					
					// 必须将生成的种子存入中间件，供 0x02 比对使用
                    vUdsSetCurrentSeed(usSeed);
					//把 s_ucSeedRequested 置为 1
                    vUdsSetSeedRequested(1U);
					
					// 抑制肯定响应位校验：如果是 0x80，则不回复
					if ((pucReqData[1] & 0x80U) != 0U)
					{
						return 0U;
					}
					
					if (usRespMaxLen >= 4U)
                    {
                        pucRespData[0] = (uint8_t)(ucSid + 0x40U);
                        pucRespData[1] = ucSubFunc;
                        pucRespData[2] = (uint8_t)(usSeed >> 8U);
                        pucRespData[3] = (uint8_t)(usSeed & 0xFFU);
                        return 4U;
                    }
					break;
				}
				case 0x02:
                {
					if (usReqLen != 4U)
					{
						return vUdsBuildNegativeResponse(ucSid, UDS_NRC_INCORRECT_LENGTH, pucRespData, usRespMaxLen);
					}
					
					// 发送密钥前，也必须检查是否处于锁定延时中
                    if ((HAL_GetTick() - ulUdsGetLockoutTimestamp()) < UDS_SEC_LOCKOUT_DELAY_MS)
                    {
                        return vUdsBuildNegativeResponse(ucSid, UDS_NRC_REQUIRED_TIME_DELAY, pucRespData, usRespMaxLen);
                    }
					
					if(ucUdsGetSeedRequested() == 0U)
					{
						return vUdsBuildNegativeResponse(ucSid, UDS_NRC_REQUEST_SEQUENCE_ERROR, pucRespData, usRespMaxLen);
					}
					// 提取诊断仪发来的 Key
                    uint16_t usKeyRecv = ((uint16_t)pucReqData[2] << 8) | pucReqData[3];
					// 提取种子，计算期望的 Key
                    uint16_t usSeed = ucUdsGetCurrentSeed();
//                    uint16_t usKeyExpected = usSeed + 0x1111U;
					uint16_t usKeyExpected = usSeed;
					
					if(usKeyRecv == usKeyExpected)
					{
						// 校验成功：解锁、清除种子标志防重放
                        vUdsSetSecurityLevel(1U);
                        vUdsSetSeedRequested(0U);
						
						//解锁成功后，必须把之前的失败次数清零
                        vUdsSetFailedAttempts(0U);
						
						// 抑制肯定响应位校验：如果是 0x80，则不回复
						if ((pucReqData[1] & 0x80U) != 0U)
						{
							return 0U;
						}
						
						// 返回肯定响应 67 02
                        if (usRespMaxLen >= 2U)
                        {
                            pucRespData[0] = (uint8_t)(ucSid + 0x40U);
                            pucRespData[1] = ucSubFunc;
                            return 2U;
                        }
					}
					else
					{
						uint8_t failCount = ucUdsGetFailedAttempts() + 1U;
						vUdsSetFailedAttempts(failCount);
						
						if (failCount >= UDS_SEC_MAX_ATTEMPTS)
						{
							// 触发锁定
							vUdsSetLockoutTimestamp(HAL_GetTick());
							return vUdsBuildNegativeResponse(ucSid, UDS_NRC_EXCEED_NUM_OF_ATTEMPTS, pucRespData, usRespMaxLen);
						}
						else
						{
							return vUdsBuildNegativeResponse(ucSid, UDS_NRC_INVALID_KEY, pucRespData, usRespMaxLen);
						}
					}
					break;
				}
				default:
                    //  不支持该子功能
                    return vUdsBuildNegativeResponse(ucSid, UDS_NRC_SUB_FUNC_NOT_SUPPORTED, pucRespData, usRespMaxLen);
			}
		}
		case UDS_SID_WRITE_DATA_BY_ID: // 0x2E 服务，写DID
        {
            // 1. 长度校验：至少需要 4 字节 (SID + DID_H + DID_L + 至少1字节数据)
            if (usReqLen < 4U)
            {
                return vUdsBuildNegativeResponse(ucSid, UDS_NRC_INCORRECT_LENGTH, pucRespData, usRespMaxLen);
            }

            // 默认会话不允许写数据
            if (ucUdsGetSession() == UDS_SESSION_DEFAULT)
            {
                return vUdsBuildNegativeResponse(ucSid, UDS_NRC_CONDITIONS_NOT_CORRECT, pucRespData, usRespMaxLen);
            }

            // 2. 提取 DID
            uint16_t usDid = ((uint16_t)pucReqData[1] << 8) | pucReqData[2];

            // 3. 匹配 DID
            if (usDid == UDS_DID_CUSTOM_DATA)
            {
                // 4. 检查是否通过了安全访问（0x27）
				if(ucUdsGetSecurityLevel() == 0U)
				{
					return vUdsBuildNegativeResponse(ucSid, UDS_NRC_SECURITY_DENIED, pucRespData, usRespMaxLen);
				}
                
                // 5. 执行写入操作（这里假设写入 1 个字节数据到全局变量 g_ucCustomData）
                g_ucCustomData = pucReqData[3]; 
               
                // 6. 组装肯定响应 (6E F1 A0)
                if (usRespMaxLen >= 3U)
                {
                    pucRespData[0] = (uint8_t)(ucSid + 0x40U); // 0x6E
                    pucRespData[1] = pucReqData[1];
                    pucRespData[2] = pucReqData[2];
                    return 3U;
                }
            }
            else
            {
                // 不支持该 DID
                return vUdsBuildNegativeResponse(ucSid, UDS_NRC_REQUEST_OUT_OF_RANGE, pucRespData, usRespMaxLen);
            }
            break;
        }
        default:
            return vUdsBuildNegativeResponse(ucSid, UDS_NRC_SERVICE_NOT_SUPPORTED, pucRespData, usRespMaxLen);
    }
    
    return 0U;
}
