#ifndef TEST_APP_BIN_H
#define TEST_APP_BIN_H

#include <stdint.h>
#include "project.h"

#if (CAN_NODE_ROLE == CAN_NODE_SENDER)

extern const uint8_t s_TestAppBin[];
extern const uint32_t s_ulTestAppBinLen;

#endif

#endif
