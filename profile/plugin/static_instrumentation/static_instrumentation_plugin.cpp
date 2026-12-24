// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Advanced Micro Devices, Inc. All rights reserved

#define XDP_PLUGIN_SOURCE

#include<regex>
#include<string>

#include "core/common/device.h"
#include "core/common/message.h"
#include "core/common/smi/smi.h"
#include "core/common/query_requests.h"
#include "core/common/api/bo_int.h"
#include "core/common/api/hw_context_int.h"

#include "xdp/profile/plugin/static_instrumentation/static_instrumentation_plugin.h"
#include "xdp/profile/plugin/static_instrumentation/static_instrumentation_impl.h"
#include "xdp/profile/plugin/vp_base/info.h"
#include "xdp/profile/device/utility.h"
#include "xdp/profile/plugin/vp_base/utility.h"

#ifdef XDP_CLIENT_BUILD
#include "xdp/profile/plugin/static_instrumentation/clientDev/static_instrumentation.h"
#endif

namespace xdp {

  bool StaticInstrumentationPlugin::live = false;

  uint32_t ParseStaticInstrumentationBufferSizeConfig()
  {
    uint32_t bufSz = 0;
    std::string szCfgStr = xrt_core::config::get_static_instrumentation_settings_buffer_size();
    std::smatch subStr;

    std::stringstream msg;

    const std::regex validSzRegEx("\\s*([0-9]+)\\s*(K|k|M|m|)\\s*");
    if (std::regex_match(szCfgStr, subStr, validSzRegEx)) {
      uint32_t szKB = 0;
      try {
        if ("K" == subStr[2] || "k" == subStr[2]) {
          szKB = (uint32_t)std::stoull(subStr[1]);
        } else if ("M" == subStr[2] || "m" == subStr[2]) {
          // Convert to KB now
          szKB = (uint32_t)std::stoull(subStr[1]) * uint_constants::one_kb;
        }
        if (0 != (szKB % RECORD_TIMER_ENTRY_SZ_IN_BYTES)) {
          /* Adjust given Static Instrumentation Buffer Size for alignment to avoid incorrect reads when Host Buffer
           * gets overwritten with excess record timer data.
           */
          uint32_t q = szKB / RECORD_TIMER_ENTRY_SZ_IN_BYTES;
          // Round up to next 12KB aligned size 
          szKB = (q + 1) * RECORD_TIMER_ENTRY_SZ_IN_BYTES;
          bufSz = szKB * uint_constants::one_kb;
          std::stringstream amsg;
          amsg << "Adjusting given Static Instrumentation Buffer Size " << szCfgStr
               << " to 0x" << std::hex << bufSz << std::dec << " (in bytes) for alignment." << std::endl;
          xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT", amsg.str());
        } else if (szKB) {
          bufSz = szKB * uint_constants::one_kb;
        }
      } catch (const std::exception &e) {
        msg << "Hit exception " << e.what() << ". ";
      }
    }
    if (0 == bufSz) {
      bufSz = 0x30000;
      msg << "Invalid string " << szCfgStr << " specified for Static Instrumentation Buffer Size. Using default size of 192KB." << std::endl;
      xrt_core::message::send(xrt_core::message::severity_level::warning, "XRT", msg.str());
    }
    
    return bufSz;
  }

  StaticInstrumentationPlugin::StaticInstrumentationPlugin()
    : XDPPlugin(),
      mBufSz(0)
  {
    StaticInstrumentationPlugin::live = true;

    db->registerPlugin(this);
    db->registerInfo(info::static_instrumentation);
  }

  StaticInstrumentationPlugin::~StaticInstrumentationPlugin()
  {
    if (VPDatabase::alive()) {
      try {
        StaticInstrumentationPlugin::live = false;
        writeAll(false);
      }
      catch (...) {
      }
      db->unregisterPlugin(this);
    }

    StaticInstrumentationPlugin::live = false;
  }

  bool StaticInstrumentationPlugin::alive()
  {
    return StaticInstrumentationPlugin::live;
  }

  void StaticInstrumentationPlugin::updateDevice(void* hwCtxImpl)
  {
    xrt_core::message::send(xrt_core::message::severity_level::info, "XRT",
          "In Static Instrumentation Plugin : updateDevice.");

#ifdef XDP_CLIENT_BUILD

    if (mMultiImpl.find(hwCtxImpl) != mMultiImpl.end()) {
      // Same Hardware Context Implementation uses the same impl and buffer
      return;
    }

    if (0 == mBufSz)
      mBufSz = ParseStaticInstrumentationBufferSizeConfig();

    xrt::hw_context hwContext = xrt_core::hw_context_int::create_hw_context_from_implementation(hwCtxImpl);
    std::shared_ptr<xrt_core::device> coreDevice = xrt_core::hw_context_int::get_core_device(hwContext);

    xrt_core::message::send(xrt_core::message::severity_level::info, "XRT", "Identify flow type");

    bool isFullELFFlow = false;
    try {
      isFullELFFlow = xrt_core::hw_context_int::get_elf_flow(hwContext);
    } catch (const std::exception& e) {
      std::stringstream msg;
      msg << e.what() << " Static Instrumentation cannot be enabled before complete configuration." << std::endl;
      xrt_core::message::send(xrt_core::message::severity_level::warning, "XRT", msg.str());
      return;
    }

    uint64_t deviceId = 0;
    uint64_t implId   = 0;
    if (isFullELFFlow) {
      /* For Full ELF flow, debug buffer configuration happens only once
       * for a fully configured HWCtx, even if multiple elfs are loaded.
       * Due to unavailability of metadata, number of uC is set to
       * number of columns in the HWCtx.
       */
      xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT", "In Full ELF flow");

      deviceId = (db->getStaticInfo()).getHwCtxImplUidElf(hwCtxImpl);
      implId   = mMultiImpl.size();  // to match output file naming convention
  
      std::string deviceName = "";
      try {
        deviceName = xrt_core::device_query<xrt_core::query::rom_vbnv>(coreDevice);
      } catch (const xrt_core::query::no_such_key&) {
        xrt_core::message::send(xrt_core::message::severity_level::warning, "XRT", "Failed to retrieve Device Name");
      } catch (const std::exception &) {
        xrt_core::message::send(xrt_core::message::severity_level::warning, "XRT", "Failed to retrieve Device Name");
      }
      (db->getStaticInfo()).updateDeviceFromCoreDeviceElf(deviceId, coreDevice);
      (db->getStaticInfo()).setDeviceName(deviceId, deviceName);

    } else {
      // xclbin flow
      deviceId = (db->getStaticInfo()).getHwCtxImplUid(hwCtxImpl);
      implId   = mMultiImpl.size();  // to match output file naming convention
  
      std::string deviceName = util::getDeviceName(hwCtxImpl, true);
  
      (db->getStaticInfo()).updateDeviceFromCoreDevice(deviceId, coreDevice);
      (db->getStaticInfo()).setDeviceName(deviceId, deviceName);
    }

    xrt_core::bo_int::use_type boType = xrt_core::bo_int::use_type::uc_debug;

    xrt_core::message::send(xrt_core::message::severity_level::info, "XRT", "Identify Device Type");
    try {
      auto pcieId = xrt_core::device_query<xrt_core::query::pcie_id>(coreDevice);
      xrt_core::smi::smi_hardware_config smiHw;
      auto hwType = smiHw.get_hardware_type(pcieId);
      switch (hwType) {
        case xrt_core::smi::smi_hardware_config::hardware_type::phx:
        case xrt_core::smi::smi_hardware_config::hardware_type::stxA0:
        case xrt_core::smi::smi_hardware_config::hardware_type::stxB0:
        case xrt_core::smi::smi_hardware_config::hardware_type::stxH:
        case xrt_core::smi::smi_hardware_config::hardware_type::krk1:
          boType = xrt_core::bo_int::use_type::debug;
          break;
        default:
          break;
      }
    } catch (const std::exception& e) {
      std::stringstream msg;
      msg << e.what() << " Static Instrumentation cannot be enabled without Device Type and Buffer Type identification." << std::endl;
      xrt_core::message::send(xrt_core::message::severity_level::warning, "XRT", msg.str());
      return;
    }

    xrt_core::message::send(xrt_core::message::severity_level::info, "XRT", "Create Client Implementation");
    mMultiImpl[hwCtxImpl] = std::make_pair(implId, std::make_unique<StaticInstrumentationClientDevImpl>(db, mBufSz, boType));
    auto siImpl = mMultiImpl[hwCtxImpl].second.get();
    siImpl->updateDevice(hwCtxImpl, deviceId);

    try {
      if (!isFullELFFlow) {
        xrt::hw_context::cfg_type hwCtxCfgMap = xrt_core::hw_context_int::get_cfg_map(hwContext);
        auto itr = hwCtxCfgMap.find("hw_context_name");
        if (hwCtxCfgMap.end() != itr) {
          siImpl->setHWContextName(itr->second);
        }
      }
    } catch (const std::exception& e) {
      std::stringstream msg;
      msg << e.what() << " Failed while accessing config map for HW Context Name. " << std::endl;
      xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT", msg.str());
    }

    try {
      const auto pmode = xrt_core::device_query<xrt_core::query::performance_mode>(coreDevice);
      siImpl->setPowerMode(xrt_core::query::performance_mode::parse_status(pmode));
    } catch (const xrt_core::query::no_such_key&) {
      xrt_core::message::send(xrt_core::message::severity_level::warning, "XRT", "Failed to retrieve Power Mode");
    } catch (const std::exception &) {
      xrt_core::message::send(xrt_core::message::severity_level::warning, "XRT", "Failed to retrieve Power Mode");
    }

#else
    (void)hwCtxImpl;
#endif

  }

  void StaticInstrumentationPlugin::finishflushDevice(void* hwCtxImpl)
  {
    xrt_core::message::send(xrt_core::message::severity_level::info, "XRT",
          "In Static Instrumentation Plugin : finish flush Device.");

#if defined(XDP_CLIENT_BUILD)
    if (mMultiImpl.empty()) {
      xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT",
          "In Static Instrumentation Plugin : No active HW Context found. So no data flush done.");
      return;   
    }
    std::map<void* /*hwCtxImpl*/,
             std::pair<uint64_t /* implId */, std::unique_ptr<StaticInstrumentationImpl>>>::iterator itr;

    itr = mMultiImpl.find(hwCtxImpl);
    if (itr == mMultiImpl.end()) {
      xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT",
          "Cannot retrieve Static Instrumentation data as a new HW Context Implementation is passed.");
      return;
    }

    itr->second.second->finishflushDevice(hwCtxImpl, itr->second.first);
    itr->second.second.reset(nullptr);
    mMultiImpl.erase(itr);
#else
    (void)hwCtxImpl;
#endif
  }

  void StaticInstrumentationPlugin::writeAll(bool /*openNewFiles*/)
  {
#if defined(XDP_CLIENT_BUILD)
    for (auto &e : mMultiImpl) {
      if (nullptr == e.second.second)
        continue;
      e.second.second->finishflushDevice(e.first, e.second.first);
      e.second.second.reset(nullptr);
    }
    mMultiImpl.clear();
    xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT",
        "In Static Instrumentation Plugin : All data have been dumped.");
#endif
  }

  void StaticInstrumentationPlugin::broadcast(VPDatabase::MessageType msgType, void* /*blob*/)
  {
    switch(msgType)
    {
      case VPDatabase::READ_RECORD_TIMESTAMPS:
      {
        writeAll(false);
        break;
      }
      default:
        break;
    }
  }
}
