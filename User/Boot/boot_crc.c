
#include "stm32f1xx_hal.h"
#include "boot_crc.h"
#include "project.h"
/**
 * @brief   Bootloader CRC32 计算函数（标准CRC32）
 * @param   pucData      待计算CRC的数据首地址
 * @param   ulLen        待计算数据长度，单位：字节
 * @retval  计算得到的32位CRC校验值
 * @note    用于Bootloader校验APP固件完整性，结果和元数据中ulCrc32比对
 */
uint32_t ulBootCrc32(const uint8_t *pucData, uint32_t ulLen)
{
    if (pucData == NULL) return 0U;

    uint32_t ulCrc = 0xFFFFFFFFU;

    for (uint32_t i = 0U; i < ulLen; i++)
    {
        ulCrc = ulCrc^(uint32_t)pucData[i];

        for (uint8_t j = 0U; j < 8U; j++)
        {
            /* 判断最低位；最低位为 1 时右移后异或 0xEDB88320U，否则只右移 */
			if ((ulCrc & 1U) != 0U)
			{
				ulCrc = (ulCrc >> 1) ^ 0xEDB88320U;
			}else ulCrc = ulCrc >> 1;
			
        }
    }

    return ulCrc ^ 0xFFFFFFFFU;
}
