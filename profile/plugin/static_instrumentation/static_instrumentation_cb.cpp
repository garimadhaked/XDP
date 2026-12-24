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

#define XDP_PLUGIN_SOURCE

#include "xdp/profile/plugin/static_instrumentation/static_instrumentation_cb.h"
#include "xdp/profile/plugin/static_instrumentation/static_instrumentation_plugin.h"

namespace xdp {

  static StaticInstrumentationPlugin staticInstrumentationPluginInstance;

  static void updateDeviceStaticInstr(void* hwCtxImpl)
  {
    if (StaticInstrumentationPlugin::alive()) {
      staticInstrumentationPluginInstance.updateDevice(hwCtxImpl);
    } 
  } 

  static void finishflushDeviceStaticInstr(void* hwCtxImpl)
  {
    if (StaticInstrumentationPlugin::alive()) {
      staticInstrumentationPluginInstance.finishflushDevice(hwCtxImpl);
    } 
  } 

} // end namespace xdp

extern "C"
void updateDeviceStaticInstr(void* hwCtxImpl)
{
  xdp::updateDeviceStaticInstr(hwCtxImpl);
}

extern "C"
void finishflushDeviceStaticInstr(void* hwCtxImpl)
{
  xdp::finishflushDeviceStaticInstr(hwCtxImpl);
}
