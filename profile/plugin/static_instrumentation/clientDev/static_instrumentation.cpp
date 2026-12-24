// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Advanced Micro Devices, Inc. All rights reserved

#define XDP_PLUGIN_SOURCE

#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/json_parser.hpp>

#include <chrono>
#include <fstream>
#include <regex>

#include "core/common/api/hw_context_int.h"
#include "core/common/device.h"
#include "core/common/message.h"

#include "core/include/xrt/xrt_bo.h"
#include "core/include/xrt/xrt_kernel.h"

#include "xdp/profile/database/database.h"
#include "xdp/profile/database/static_info/aie_util.h"
#include "xdp/profile/plugin/static_instrumentation/clientDev/static_instrumentation.h"
#include "xdp/profile/plugin/vp_base/utility.h"

namespace xdp {

  class ResultBOContainer
  {
    public:
      xrt::bo  mBO;
      ResultBOContainer(void* hwCtxImpl, uint32_t sz, xrt_core::bo_int::use_type boType)
      {
        mBO = xrt_core::bo_int::create_bo(
                xrt_core::hw_context_int::create_hw_context_from_implementation(hwCtxImpl),
                sz,
                boType);
      }
      ~ResultBOContainer() {}

      void 
      syncFromDevice()
      {
        mBO.sync(XCL_BO_SYNC_BO_FROM_DEVICE);
      }
      uint32_t*
      map()
      {
        return mBO.map<uint32_t*>();
      }
  };

  StaticInstrumentationClientDevImpl::StaticInstrumentationClientDevImpl(VPDatabase*dB, uint32_t sz,
          xrt_core::bo_int::use_type bt)
    : StaticInstrumentationImpl(dB, sz),
      mBOType(bt)
  {
    xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT", 
              "Created Static Instrumentation Plugin for Client Device.");
  }

  StaticInstrumentationClientDevImpl::~StaticInstrumentationClientDevImpl()
  {
    xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT", 
              "In destructor for Static Instrumentation Plugin for Client Device.");
  }

  void StaticInstrumentationClientDevImpl::updateDevice(void* hwCtxImpl, uint64_t devId)
  {
    xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT", 
              "In StaticInstrumentationClientDevImpl::updateDevice");

    std::vector<UCInfo> activeUCs;
    std::map<uint32_t, size_t> activeUCsegmentMap;


    std::string bufCfg = xrt_core::config::get_static_instrumentation_settings_buffer_config();
    if (!bufCfg.empty()) {
      try {
        std::istringstream ss(bufCfg);

        boost::property_tree::ptree ptBufCfg;
        boost::property_tree::read_json(ss, ptBufCfg);

        for (const auto& e: ptBufCfg) {
          activeUCs.emplace_back(e.second.get<uint8_t>("shim_column"), e.second.get<uint8_t>("index"));
        }
      } catch (const boost::property_tree::json_parser_error& e) {
        std::stringstream errMsg;
        errMsg << " Microcontroller config JSON parsing failed: " << e.what()
               << std::endl;
        xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT", errMsg.str());
      } catch (const boost::property_tree::ptree_bad_data& e) {
        std::stringstream errMsg;
        errMsg << " Data type mismatch while parsing Microcontroller config JSON"
               << e.what()
               << std::endl;
        xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT", errMsg.str());
      } catch (...) {
        std::stringstream errMsg;
        errMsg << " Microcontroller config parsing failed. "
               << std::endl;
        xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT", errMsg.str());
      }
    }

    auto metadataReader = (db->getStaticInfo()).getAIEmetadataReader(devId);
    if (nullptr == metadataReader) {
      xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT",
        "AIE Metadata is not found.");
    }

    if (activeUCs.empty() && metadataReader && 5 < metadataReader->getHardwareGeneration()) {
      if (xrt_core::bo_int::use_type::uc_debug != mBOType) {
        xrt_core::message::send(xrt_core::message::severity_level::warning, "XRT",
          "Device type does not match with HW Gen in AIE_TRACE_METADATA.");
        mBOType = xrt_core::bo_int::use_type::uc_debug;
      }

      activeUCs = metadataReader->getActiveMicroControllers();
    }

    if (xrt_core::bo_int::use_type::uc_debug == mBOType) {
      if (activeUCs.empty()) {
        // Active UC info is not available
        // Split Debug Buffer per column in HW Ctx
        boost::property_tree::ptree aiePartitionPt = xdp::aie::getAIEPartitionInfo(hwCtxImpl);
        uint32_t nCol = static_cast<uint32_t>(aiePartitionPt.back().second.get<uint64_t>("num_cols"));
  
        std::stringstream numSegmentMsg;
        numSegmentMsg << " AIE_TRACE_METADATA and/or Active MicroController information is not available. "
            << " By default, assuming 1 controller per column in HW Context."
            << " Found " << nCol << " columns in the HW Context,"
            << " hence, splitting buffer to " << nCol << " segments."
            << " Please check the number of columns used by the design." << std::endl;
        xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT", numSegmentMsg.str());
  
        for (uint32_t i = 0; i < nCol; i++) {
          activeUCs.emplace_back((uint8_t)i /*col*/, (uint8_t)0 /*index*/);
        }
      }
      mNumBufSegments = static_cast<uint32_t>(activeUCs.size());

      /*
      * For now, each buffer segment is equal sized.
      */
      uint32_t alignment = mNumBufSegments * RECORD_TIMER_ENTRY_SZ_IN_BYTES;
      uint32_t remBytes  = mBufSz % alignment;
      if (0 != remBytes) {
        mBufSz -= remBytes;
      }
      uint32_t segmentSzInBytes = mBufSz / mNumBufSegments;
      for (auto const &e : activeUCs) {
        activeUCsegmentMap[(e.col << 1) + e.index] = segmentSzInBytes;
      }
      std::stringstream numSegmentMsg;
      numSegmentMsg << "Static Instrumentation buffer will be configured to have " 
          << mNumBufSegments << " segments, each " 
          << segmentSzInBytes << " bytes in size." << std::endl;
      xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT", numSegmentMsg.str());
    }

    try {

      /* Use a container for Debug BO for results to control its lifetime.
       * The result BO should be deleted after reading out recorded data in
       * finishFlushDevice so that AIE Profile/Debug Plugins, if enabled,
       * can use their own Debug BO to capture their data.
       */
      mResultBOHolder = std::make_unique<ResultBOContainer>(hwCtxImpl, mBufSz, mBOType);
      memset(mResultBOHolder->map(), 0, mBufSz);

    } catch (std::exception& e) {
      std::stringstream msg;
      msg << "Unable to create/initialize result buffer of size "
          << std::hex << mBufSz << std::dec
          << " Bytes for Static Instrumentation data. Cannot get Static Instrumentation info. " 
          << e.what() << std::endl;
      xrt_core::message::send(xrt_core::message::severity_level::warning, "XRT", msg.str());
      return;
    }
    xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT", 
              "Allocated buffer In StaticInstrumentationClientDevImpl::updateDevice");

    if (xrt_core::bo_int::use_type::uc_debug == mBOType) {
      try {
        xrt_core::bo_int::config_bo(mResultBOHolder->mBO, activeUCsegmentMap);
      } catch (std::exception& e) {
        std::stringstream msg;
        msg << "Unable to configure buffer for active microcontrollers. "
            << "Cannot get Static Instrumentation info. "
            << e.what() << std::endl;
        xrt_core::message::send(xrt_core::message::severity_level::warning, "XRT", msg.str());
        mResultBOHolder.reset(nullptr);
        return;
      }
      xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT", 
              "Configuration of Static Instrumentation buffer done for active microcontrollers.");
    }
  }

  void StaticInstrumentationClientDevImpl::finishflushDevice(void* /*hwCtxImpl*/, uint64_t implId)
  {
    if (!mResultBOHolder)
      return;
  
    xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT", 
              "Using Allocated buffer In StaticInstrumentationClientDevImpl::finishflushDevice");
              
    mResultBOHolder->syncFromDevice();    
    uint32_t* ptr = mResultBOHolder->map();

    // Dump the entire debug buffer as raw binary. The buffer may contain
    // ML Timeline record timers along with other static instrumentation data,
    // so the raw contents are written out without interpretation.
    std::string binFName;
    std::string jsonFName;
    if (0 == implId) {
      binFName  = "static_instrumentation.bin";
      jsonFName = "static_instrumentation.json";
    } else {
      binFName  = "static_instrumentation_" + std::to_string(implId) + ".bin";
      jsonFName = "static_instrumentation_" + std::to_string(implId) + ".json";
    }

    std::ofstream binOut(binFName, std::ios::binary);
    if (binOut.is_open()) {
      binOut.write(reinterpret_cast<const char*>(ptr), static_cast<std::streamsize>(mBufSz));
      binOut.close();
    } else {
      std::stringstream errMsg;
      errMsg << "Unable to open " << binFName << " for writing Static Instrumentation debug buffer." << std::endl;
      xrt_core::message::send(xrt_core::message::severity_level::warning, "XRT", errMsg.str());
    }

    // Write a small JSON sidecar with metadata describing the dumped buffer.
    boost::property_tree::ptree ptTop;
    boost::property_tree::ptree ptHeader;

    ptHeader.put("date", xdp::getCurrentDateTime());
    ptHeader.put("time_created", xdp::getMsecSinceEpoch());

    boost::property_tree::ptree ptSchema;
    ptSchema.put("major", "1");
    ptSchema.put("minor", "0");
    ptSchema.put("patch", "0");
    ptHeader.add_child("schema_version", ptSchema);
    ptHeader.put("device", "Client");
    if (!powerMode.empty()) {
      ptHeader.put("power_mode", powerMode);
    }
    ptHeader.put("buffer_size", mBufSz);
    ptHeader.put("num_buffer_segments", mNumBufSegments);
    ptHeader.put("raw_dump_file", binFName);
    if (!mHwCtxName.empty()) {
      ptHeader.put("hw_context_name", mHwCtxName);
    }
    ptTop.add_child("header", ptHeader);

    std::ostringstream oss;
    boost::property_tree::write_json(oss, ptTop);

    // Remove quotes from value strings
    std::regex reg("\\\"((-?[0-9]+\\.{0,1}[0-9]*)|(null)|())\\\"(?!\\:)");
    std::string result = std::regex_replace(oss.str(), reg, "$1");

    std::ofstream jsonOut;
    jsonOut.open(jsonFName);
    jsonOut << result;
    jsonOut.close();

    std::stringstream msg1;
    msg1 << "Finished writing " << binFName << " and " << jsonFName
         << " in StaticInstrumentationClientDevImpl::finishflushDevice." << std::endl;
    xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT", msg1.str());
  
    /* Delete the result BO so that AIE Profile/Debug Plugins, if enabled,
     * can use their own Debug BO to capture their data.
     */
    mResultBOHolder.reset(nullptr);
  }
}
