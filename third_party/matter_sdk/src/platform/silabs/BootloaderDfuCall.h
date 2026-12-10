/*
 *
 *    Copyright (c) 2026 Project CHIP Authors
 *    All rights reserved.
 *
 *    Licensed under the Apache License, Version 2.0 (the "License");
 *    you may not use this file except in compliance with the License.
 *    You may obtain a copy of the License at
 *
 *        http://www.apache.org/licenses/LICENSE-2.0
 *
 *    Unless required by applicable law or agreed to in writing, software
 *    distributed under the License is distributed on an "AS IS" BASIS,
 *    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *    See the License for the specific language governing permissions and
 *    limitations under the License.
 */

#pragma once

#include "em_device.h" // Defines _SILICON_LABS_32B_SERIES_2 used below

#ifdef _SILICON_LABS_32B_SERIES_2
#include "sl_core.h"

// Series 2 bootloader calls must run in a critical section for thread safety.
#define WRAP_BL_DFU_CALL(code)                                                                                                     \
    {                                                                                                                              \
        CORE_CRITICAL_SECTION(code;)                                                                                               \
    }
#else
// Series 3 bootloader calls use an RTOS mutex and must not run in a critical section.
#define WRAP_BL_DFU_CALL(code)                                                                                                     \
    {                                                                                                                              \
        code;                                                                                                                      \
    }
#endif

#if (!defined(SL_WIFI) || !SL_WIFI) && defined(_SILICON_LABS_32B_SERIES_3)
#include <platform/CHIPDeviceLayer.h>
#endif

namespace chip {
namespace DeviceLayer {
namespace Silabs {

// SE access is not thread safe. It asserts if other tasks access it during bootloader_verifyImage or
// bootloader_setImageToBootload - MATTER-4155 - PLATFORM_HYD-3235
inline void LockRadioProcessing()
{
#if (!defined(SL_WIFI) || !SL_WIFI) && defined(_SILICON_LABS_32B_SERIES_3)
    ThreadStackMgr().LockThreadStack();
#endif
}

inline void UnlockRadioProcessing()
{
#if (!defined(SL_WIFI) || !SL_WIFI) && defined(_SILICON_LABS_32B_SERIES_3)
    ThreadStackMgr().UnlockThreadStack();
#endif
}

} // namespace Silabs
} // namespace DeviceLayer
} // namespace chip
