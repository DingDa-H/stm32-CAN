/**
 * @brief       UDS 应用业务层
 * @version     DingDa-H
 * @data        20261130
 * @note        实现具体的 UDS 服务逻辑（如 0x10 会话控制、0x22 读数据）
 * @note        通过回调函数的形式，供中间件层调用
 */
#ifndef __UDS_APP_H
#define __UDS_APP_H

#include <stdint.h>

/**
 * @brief   处理 UDS 业务服务分发
 * @param   ucSid       服务 ID
 * @param   pucReqData  请求数据缓冲
 * @param   usReqLen    请求数据长度
 * @param   pucRespData 响应数据缓冲（由业务层填充）
 * @param   usRespMaxLen 响应缓冲的最大容量（防止越界）
 * @retval  返回实际生成的响应长度（正响应或否定响应），如果为 0 则代表不响应
 */
uint16_t ucUdsAppHandleService(uint8_t ucSid, const uint8_t *pucReqData, uint16_t usReqLen, uint8_t *pucRespData, uint16_t usRespMaxLen);

#endif
