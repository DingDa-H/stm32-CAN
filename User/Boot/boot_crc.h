/**
 * @brief 		boot crc配置层，提供APP固件CRC32校验接口，用于元数据固件完整性校验
 * @version 	DingDa-H	
 * @data 		20261219	
 * @note 		依赖硬件CRC或软件CRC算法，校验范围为APP分区有效固件区间
 * @note 		配合 stBootMetaTdf 中的 ulCrc32 使用，上电Bootloader校验固件是否损坏
 */


#ifndef __BOOT_CRC_H_
#define __BOOT_CRC_H_
#include <stdint.h>


uint32_t ulBootCrc32(const uint8_t *pucData, uint32_t ulLen);



#endif

