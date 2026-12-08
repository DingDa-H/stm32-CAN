#include "uds_app.h"
#include "uds_cfg.h"
#include "uds_mid.h"
#include <string.h>
#include "stm32f1xx_hal.h"

//服务回调函数声明
static uint8_t 	ucUdsHandleReadData(const uint8_t *pucReq, uint16_t usReqLen, uint8_t *pucResp, uint16_t *pusRespLen);
static uint8_t 	ucUdsHandleTesterPresent(const uint8_t *pucReq, uint16_t usReqLen, uint8_t *pucResp, uint16_t *pusRespLen);
static uint8_t 	ucUdsHandleSession(const uint8_t *pucReq, uint16_t usReqLen, uint8_t *pucResp, uint16_t *pusRespLen);
static uint8_t ucUdsHandleSecurity(const uint8_t *pucReq, uint16_t usReqLen, uint8_t *pucResp, uint16_t *pusRespLen);
static uint8_t ucUdsHandleWriteData(const uint8_t *pucReq, uint16_t usReqLen, uint8_t *pucResp, uint16_t *pusRespLen);

//DID读写回调
static uint8_t 	ucUdsWriteCustom(const uint8_t *pucData, uint16_t usLen);
static uint16_t usUdsReadVer(uint8_t *pucBuf, uint16_t usMaxLen);
static uint16_t usUdsReadSession(uint8_t *pucBuf, uint16_t usMaxLen);
static uint16_t usUdsReadCustom(uint8_t *pucBuf, uint16_t usMaxLen);
static uint16_t usUdsReadVin(uint8_t *pucBuf, uint16_t usMaxLen);

//辅助函数
static uint8_t ucGetCurrentSessionMask(void);


uint8_t g_ucCustomData = 0;			//0x2E服务测试用

// 在 .c 文件内部使用 static const，放入 Flash，且只供本文件访问
static const stUdsDidTdf c_astUdsDidTable[] = 
{
    //DID       		   	读长  写长  会话掩码 					 			 安全等级  	读函数      		 写函数
    { UDS_DID_VIN,         	17U,  0U,   SESSION_MASK_DEFAULT | SESSION_MASK_EXT, 0U, 		usUdsReadVin,    	 NULL },
    { UDS_DID_CUSTOM_DATA, 	1U,   1U,   SESSION_MASK_ALL,                        1U, 		usUdsReadCustom, 	 ucUdsWriteCustom },
    { UDS_DID_SOFTWARE_VER, 10U,  0U,   SESSION_MASK_DEFAULT | SESSION_MASK_EXT, 0U, 		usUdsReadVer, 	 	 NULL },
    { UDS_DID_SESSION, 		1U,   0U,   SESSION_MASK_ALL,                        0U, 		usUdsReadSession,  	 NULL }
};

static const stUdsServiceTdf c_astUdsServiceTable[] = {
    // SID                      	属性                            会话掩码          						安全等级   业务处理函数
    { UDS_SID_DIAG_SESSION,        	UDS_ATTR_SUPPORT_SUPPRESS,   	SESSION_MASK_ALL,   					0U,        ucUdsHandleSession   },    //0x10U
    { UDS_SID_TESTER_PRESENT,      	UDS_ATTR_SUPPORT_SUPPRESS,   	SESSION_MASK_ALL,   					0U,        ucUdsHandleTesterPresent },//0x3EU
    { UDS_SID_READ_DATA_BY_ID,     	0U,                          	SESSION_MASK_ALL,   					0U,        ucUdsHandleReadData  },    //0x22U
    { UDS_SID_SECURITY_ACCESS,    	UDS_ATTR_SUPPORT_SUPPRESS,    	SESSION_MASK_EXT | SESSION_MASK_PROG,   0U,        ucUdsHandleSecurity  },    //0x27U
    { UDS_SID_WRITE_DATA_BY_ID,   	0U,                           	SESSION_MASK_PROG | SESSION_MASK_EXT,  	0U,        ucUdsHandleWriteData }     //0x2EU
    // 注意：安全等级0，虽然表里写了，但0x2E内部还是要去查DID表的安全等级
};


#define UDS_DID_TABLE_SIZE (sizeof(c_astUdsDidTable) / sizeof(c_astUdsDidTable[0]))
#define UDS_SERVICE_TABLE_SIZE (sizeof(c_astUdsServiceTable) / sizeof(c_astUdsServiceTable[0]))


// 1. 辅助函数：根据当前会话获取掩码
static uint8_t ucGetCurrentSessionMask(void)
{
    switch (ucUdsGetSession())
    {
        case UDS_SESSION_DEFAULT:     return SESSION_MASK_DEFAULT;
        case UDS_SESSION_PROGRAMMING: return SESSION_MASK_PROG;
        case UDS_SESSION_EXTENDED:    return SESSION_MASK_EXT;
        default:                      return SESSION_MASK_DEFAULT;
    }
}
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
	
	for (uint8_t i = 0; i < UDS_SERVICE_TABLE_SIZE; i++)
	{
		if (c_astUdsServiceTable[i].ucSid == ucSid)
		{
			
			uint16_t usRespLen = usRespMaxLen;
			
			// 服务级权限校验（会话校验）
			uint8_t ucCurMask = ucGetCurrentSessionMask();
			if ((c_astUdsServiceTable[i].ucSessionMask & ucCurMask) == 0U) 
			{
				return vUdsBuildNegativeResponse(ucSid, UDS_NRC_CONDITIONS_NOT_CORRECT, pucRespData, usRespMaxLen);
			}
			
			// 服务级安全等级校验
			if (ucUdsGetSecurityLevel() < c_astUdsServiceTable[i].ucSecurityLevel)
			{
				return vUdsBuildNegativeResponse(ucSid, UDS_NRC_SECURITY_DENIED, pucRespData, usRespMaxLen);
			}

			// 校验通过，调用具体的业务函数
			uint8_t ucNrc = c_astUdsServiceTable[i].pfnSvcHandler(pucReqData, usReqLen, pucRespData, &usRespLen);
			if (ucNrc == 0U)
			{
				// 检查该服务是否支持抑制位（看表属性） 且 请求子功能是否带了抑制位（Bit 7）
                if ((c_astUdsServiceTable[i].ucSvcAttr & UDS_ATTR_SUPPORT_SUPPRESS) && 
                    ((pucReqData[1] & 0x80U) != 0U))
                {
                    return 0U; 				// 成功，但被抑制了，不发送肯定响应
                }
                return usRespLen; 			// 正常返回长度，准备发送肯定响应
			}
			else
            {
                // 业务失败：不管带没带抑制位，必须返回 NRC！
                return vUdsBuildNegativeResponse(ucSid, ucNrc, pucRespData, usRespMaxLen);
            }
		}	
	}
	return vUdsBuildNegativeResponse(ucSid, UDS_NRC_SERVICE_NOT_SUPPORTED, pucRespData, usRespMaxLen);
}
// --- DID 读写回调 ---

/**
     * @brief DID 读回调函数指针（对应服务 0x22）
     * @param pucBuf      存放读出数据的缓存
     * @param usMaxLen    缓存最大可用长度，防止溢出
     * @return            实际读出的数据字节数；返回 0 表示读取失败
     */
// 读 VIN 码 (原本在 case UDS_DID_VIN 里)
static uint16_t usUdsReadVin(uint8_t *pucBuf, uint16_t usMaxLen)
{
    if (usMaxLen < 17U) return 0U;
    const uint8_t c_aucVin[17] = {'L','S','V','1','2','3','4','5','6','7','8','9','0','A','B','C','D'};
    for(uint16_t i=0U; i < 17U; i++) pucBuf[i] = c_aucVin[i];
    return 17U;
}

// @return            实际读出的数据字节数；返回 0 表示读取失败
// 读自定义数据 (原本在 case UDS_DID_CUSTOM_DATA 里)
static uint16_t usUdsReadCustom(uint8_t *pucBuf, uint16_t usMaxLen)
{
    if (usMaxLen < 1U) return 0U;
    pucBuf[0] = g_ucCustomData;
    return 1U;
}

// 读当前会话状态
static uint16_t usUdsReadSession(uint8_t *pucBuf, uint16_t usMaxLen)
{
    if (usMaxLen < 1U) return 0U;
    pucBuf[0] = ucUdsGetSession();
    return 1U;
}
// 读软件版本号
static uint16_t usUdsReadVer(uint8_t *pucBuf, uint16_t usMaxLen)
{
    if (usMaxLen < 10U) return 0U;
	// 模拟一个 10 字节的软件版本
	const uint8_t c_aucSwVer[10] = {'V', '1', '.', '0', '.', '0', '.', '0', '0', '1'};
	// 用 for 循环把 c_aucSwVer 拷贝到 &pucResp[3] 的位置，usDataLen = 17。
	for (uint16_t i = 0U; i < 10U; i++)
	{
		pucBuf[i] = c_aucSwVer[i];
	}
	return 10U;
}

// 写自定义数据
static uint8_t ucUdsWriteCustom(const uint8_t *pucData, uint16_t usLen)
{
    if (usLen != 1U) return UDS_NRC_INCORRECT_LENGTH;
    g_ucCustomData = pucData[0];
    return 0U; // 0表示成功
}


// --- 服务处理回调 ---
/**
	* @brief UDS:		  0x10服务处理函数
	* @param pucReq       指向接收的诊断请求报文缓冲区（const，只读请求数据）
	* @param usReqLen     请求报文有效数据长度
	* @param pucResp      指向回复报文输出缓冲区，用于填充肯定/否定响应
	* @param pusRespLen   输入输出参数：入参是响应缓存最大长度；函数返回时更新为实际响应长度
	* @return 一般约定：返回UDS NRC，0代表正常可以发送肯定响应；非0为负响应错误码
	*/
static uint8_t ucUdsHandleSession(const uint8_t *pucReq, uint16_t usReqLen, uint8_t *pucResp, uint16_t *pusRespLen)
{
    // 1. 长度校验：必须是 2 字节 (SID + 子功能)
    if (usReqLen != 2U) return UDS_NRC_INCORRECT_LENGTH;
    
	// 提取子功能、& 0x7F是为了忽略抑制肯定响应位 0x80
    uint8_t subFunc = pucReq[1] & 0x7F;
	
	// 【先校验容量】
	if (*pusRespLen < 6U) return UDS_NRC_RESPONSE_TOO_LONG;
	
	// 【再修改状态】
    if (subFunc == UDS_SESSION_DEFAULT || subFunc == UDS_SESSION_PROGRAMMING || subFunc == UDS_SESSION_EXTENDED)
    {
        vUdsSetSession(subFunc);
    }
    else return UDS_NRC_SUB_FUNC_NOT_SUPPORTED;
    
    pucResp[0] = 0x50;
    pucResp[1] = subFunc;
    pucResp[2] = (uint8_t)(UDS_P2_MS >> 8);
    pucResp[3] = (uint8_t)(UDS_P2_MS & 0xFF);
    pucResp[4] = (uint8_t)((UDS_P2_STAR_MS / 10U) >> 8);
    pucResp[5] = (uint8_t)((UDS_P2_STAR_MS / 10U) & 0xFF);
    
    *pusRespLen = 6U;
    return 0U; // 0表示成功，让中间件去发送
}

// 0x3E服务回调函数	维持会话
static uint8_t ucUdsHandleTesterPresent(const uint8_t *pucReq, uint16_t usReqLen, uint8_t *pucResp, uint16_t *pusRespLen)
{
    // 1. 长度校验：必须是 2 字节 (SID + 子功能)
	if (usReqLen != 2U)
	{
		return UDS_NRC_INCORRECT_LENGTH;
	}
	uint8_t subFunc = pucReq[1] & 0x7F;
	// 2. 子功能校验（0x3E 只支持 0x00）
	if (subFunc != 0x00U)
	{
		return UDS_NRC_SUB_FUNC_NOT_SUPPORTED;
	}
	// 4. 容量校验（防御性编程，千万不能漏）
    if (*pusRespLen < 2U)
    {
        return UDS_NRC_RESPONSE_TOO_LONG; // 空间太小，打包不了响应
    }
	pucResp[0] = (uint8_t)(pucReq[0] + 0x40U); // 0x3E + 0x40 = 0x7E
	pucResp[1] = pucReq[1];
	*pusRespLen = 2U;
	
	return 0U; // 0表示成功，让中间件去发送
}

// 0x22服务回调函数	读DID
static uint8_t ucUdsHandleReadData(const uint8_t *pucReq, uint16_t usReqLen, uint8_t *pucResp, uint16_t *pusRespLen)
{
	// 1. 长度校验：必须是 3 字节 (SID + DID_H + DID_L)
	if (usReqLen != 3U) return UDS_NRC_INCORRECT_LENGTH;
	// 最大响应长度校验
	if (*pusRespLen < 3U)
	{
		return UDS_NRC_RESPONSE_TOO_LONG;
	}
	// 2. 提取 DID
	uint16_t usDid = ((uint16_t)pucReq[1] << 8) | pucReq[2];
	
	// 3. 查表
	for (uint8_t i = 0; i < UDS_DID_TABLE_SIZE; i++)
    {
        if (c_astUdsDidTable[i].usDid == usDid)
        {
			// 检查该 DID 是否支持读操作
            if (c_astUdsDidTable[i].pfnRead == NULL)
            {
                return UDS_NRC_REQUEST_OUT_OF_RANGE;
            }

            // 数据级会话权限校验
            uint8_t ucCurSessionMask = ucGetCurrentSessionMask(); // 获取当前会话掩码
            if ((c_astUdsDidTable[i].ucSessionMask & ucCurSessionMask) == 0U)
            {
                return UDS_NRC_CONDITIONS_NOT_CORRECT; // 当前会话不允许读该数据
            }

            // 数据级安全等级校验
            if (ucUdsGetSecurityLevel() < c_astUdsDidTable[i].ucSecurityLevel)
            {
                return UDS_NRC_SECURITY_DENIED; // 未解锁，禁止读取机密数据
            }
            // 4. 填充头部 
            pucResp[0] = (uint8_t)(pucReq[0] + 0x40U); 
            pucResp[1] = pucReq[1];
            pucResp[2] = pucReq[2];

            // 5. 调用表里数据对应的回调函数，注意传入的是 &pucResp[3] 和 扣除头部后的剩余长度
            uint16_t usDataLen = c_astUdsDidTable[i].pfnRead(&pucResp[3], *pusRespLen - 3U);

            if (usDataLen == 0U) 
            {
                // 如果底层读回调返回 0，说明读取失败（比如内部空间不够或者没数据）
                return UDS_NRC_REQUEST_OUT_OF_RANGE; 
            }

            // 6. 更新总长度 = 头 3 字节 + 实际数据长度
            *pusRespLen = 3U + usDataLen;
            return 0U; // 成功
        }
    }
	return UDS_NRC_REQUEST_OUT_OF_RANGE;
}

// 0x27服务回调函数	解锁 ECU，拿到高权限
static uint8_t ucUdsHandleSecurity(const uint8_t *pucReq, uint16_t usReqLen, uint8_t *pucResp, uint16_t *pusRespLen)
{
	// 1. 长度校验：必须是 >=2 字节 (SID + 子功能)
	if (usReqLen < 2U) return UDS_NRC_INCORRECT_LENGTH;
	
	if (*pusRespLen < 3U) return UDS_NRC_RESPONSE_TOO_LONG;
	
	// 2. 提取子功能	
	uint8_t ucSubFunc = pucReq[1] & 0x7FU; // 屏蔽抑制位	
	switch (ucSubFunc)
	{
		case 0x01:
		{
			 //  检查锁定状态
			if ( (HAL_GetTick() - ulUdsGetLockoutTimestamp()) < UDS_SEC_LOCKOUT_DELAY_MS )
			{
				return UDS_NRC_REQUIRED_TIME_DELAY;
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
				return UDS_NRC_INCORRECT_LENGTH;
			}
			
			// 每次重新请求种子，强制回到锁定状态
			vUdsSetSecurityLevel(0U);
			
			// 使用局部变量计算种子
//          uint16_t usSeed = (uint16_t)(HAL_GetTick() & 0xFFFFU);
			uint16_t usSeed = 0x1234U;
			if(usSeed == 0U)
			{
				usSeed = 0x1234U;
			}
			
			// 必须将生成的种子存入中间件，供 0x02 比对使用
			vUdsSetCurrentSeed(usSeed);
			//把 s_ucSeedRequested 置为 1
			vUdsSetSeedRequested(1U);
			
			if (*pusRespLen < 4U) return UDS_NRC_RESPONSE_TOO_LONG;
			
			pucResp[0] = (uint8_t)(pucReq[0] + 0x40U);
			pucResp[1] = ucSubFunc;
			pucResp[2] = (uint8_t)(usSeed >> 8U);
			pucResp[3] = (uint8_t)(usSeed & 0xFFU);
			*pusRespLen = 4U;
			return 0U;
			
		}
		case 0x02:
		{
			if (usReqLen != 4U)
			{
				return UDS_NRC_INCORRECT_LENGTH;
			}
			
			// 发送密钥前，也必须检查是否处于锁定延时中
			if ((HAL_GetTick() - ulUdsGetLockoutTimestamp()) < UDS_SEC_LOCKOUT_DELAY_MS)
			{
				return UDS_NRC_REQUIRED_TIME_DELAY;
			}
			
			if(ucUdsGetSeedRequested() == 0U)
			{
				return UDS_NRC_REQUEST_SEQUENCE_ERROR;
			}
			// 提取诊断仪发来的 Key
			uint16_t usKeyRecv = ((uint16_t)pucReq[2] << 8) | pucReq[3];
			// 提取种子，计算期望的 Key
			uint16_t usSeed = ucUdsGetCurrentSeed();
//          uint16_t usKeyExpected = usSeed + 0x1111U;
			uint16_t usKeyExpected = usSeed;
			
			if(usKeyRecv == usKeyExpected)
			{
				// 校验成功：解锁、清除种子标志防重放
				vUdsSetSecurityLevel(1U);
				vUdsSetSeedRequested(0U);
				
				//解锁成功后，必须把之前的失败次数清零
				vUdsSetFailedAttempts(0U);
								
				// 返回肯定响应 67 02
				if (*pusRespLen >= 2U)
				{
					pucResp[0] = (uint8_t)(pucReq[0] + 0x40U);
					pucResp[1] = ucSubFunc;
					*pusRespLen = 2U;
					return 0U;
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
					// 锁定后，强制要求下次必须重新请求种子！
					vUdsSetSeedRequested(0U); 
					
					return UDS_NRC_EXCEED_NUM_OF_ATTEMPTS;
				}
				else
				{
					return UDS_NRC_INVALID_KEY;
				}
			}
			break;
		}
		default:
			//  不支持该子功能
			return UDS_NRC_SUB_FUNC_NOT_SUPPORTED;
	}
	return 0U; // 0表示成功，让中间件去发送
}

// 0x2E服务回调函数	按 DID 写入数据
static uint8_t ucUdsHandleWriteData(const uint8_t *pucReq, uint16_t usReqLen, uint8_t *pucResp, uint16_t *pusRespLen)
{
	if (usReqLen < 4U)	return UDS_NRC_INCORRECT_LENGTH;
	
	// 2. 提取 DID
	uint16_t usDid = ((uint16_t)pucReq[1] << 8) | pucReq[2];
	
	// 3. 查表
	for (uint8_t i = 0; i < UDS_DID_TABLE_SIZE; i++)
	{
		if (c_astUdsDidTable[i].usDid == usDid)
        {
            
			// 检查该 DID 是否允许写 (如果写函数为空，说明不可写)
            if (c_astUdsDidTable[i].pfnWrite == NULL) 
            {
                return UDS_NRC_REQUEST_OUT_OF_RANGE;
            }
			
			// 检查会话掩码
            uint8_t ucCurSessionMask = ucGetCurrentSessionMask(); // 假设你在别处封装了这个函数
            if ((c_astUdsDidTable[i].ucSessionMask & ucCurSessionMask) == 0U)
            {
                return UDS_NRC_CONDITIONS_NOT_CORRECT; 
            }
            
            // 检查安全等级
            if (ucUdsGetSecurityLevel() < c_astUdsDidTable[i].ucSecurityLevel)
            {
                return UDS_NRC_SECURITY_DENIED;
            }
			
			// 先校验回包空间
			if (*pusRespLen < 3U) return UDS_NRC_RESPONSE_TOO_LONG;
			
			// 再执行真正的写入
            // 调用表里数据对应的回调函数，注意传入的是 &pucResp[3] 和 扣除头部后的剩余长度
            uint16_t usDataLen = c_astUdsDidTable[i].pfnWrite(&pucReq[3], usReqLen - 3U);
			
            if (usDataLen != 0U) 
			{
				return usDataLen; // 把真实的 NRC（比如 0x13）返回给中间件
			}
           
			// 填充头部 
            pucResp[0] = (uint8_t)(pucReq[0] + 0x40U); 
            pucResp[1] = pucReq[1];
            pucResp[2] = pucReq[2];
			
            // 如果成功，更新总长度 = 固定 3 字节头
			*pusRespLen = 3U; 
            return 0U; // 成功
        }
	}
	return UDS_NRC_REQUEST_OUT_OF_RANGE;
}
