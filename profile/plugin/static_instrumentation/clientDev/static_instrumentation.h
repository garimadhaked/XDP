/**
 * Copyright (C) 2026 Advanced Micro Devices, Inc. - All rights reserved
 *
 * Licensed under the Apache License, Version 2.0 (the "License"). You may
 * not use this file except in compliance with the License. A copy of the
 * License is located at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
 * WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied. See the
 * License for the specific language governing permissions and limitations
 * under the License.
 */

#ifndef XDP_PLUGIN_STATIC_INSTRUMENTATION_CLIENTDEV_IMPL_H
#define XDP_PLUGIN_STATIC_INSTRUMENTATION_CLIENTDEV_IMPL_H

#include <utility>
#include <vector>

#include "core/common/api/bo_int.h"

#include "xdp/config.h"
#include "xdp/profile/plugin/static_instrumentation/static_instrumentation_impl.h"


namespace xdp {

  class ResultBOContainer;
  class StaticInstrumentationClientDevImpl : public StaticInstrumentationImpl
  {
    std::unique_ptr<ResultBOContainer> mResultBOHolder;
    xrt_core::bo_int::use_type mBOType;
    std::string powerMode;
    std::vector<std::pair<uint8_t /*column*/, uint8_t /*index*/>> mSegmentUCs;

    public :
      StaticInstrumentationClientDevImpl(VPDatabase* dB, uint32_t sz,
          xrt_core::bo_int::use_type bt);

      ~StaticInstrumentationClientDevImpl();

      virtual void updateDevice(void* hwCtxImpl, uint64_t devId = 0);
      virtual void finishflushDevice(void* hwCtxImpl, uint64_t implId = 0);

      virtual void setPowerMode(const std::string &pMode) {
        powerMode = pMode;
      }
  };

}

#endif
