// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Advanced Micro Devices, Inc. All rights reserved

#define XDP_PLUGIN_SOURCE

#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/json_parser.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <string>
#include <vector>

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

  /* static_instrumentation.bin layout (all integers little-endian):
   *   char[8]   magic "XDPSINST"
   *   u32       version
   *   u32       header_size     payload starts at this offset
   *   u64       time_created    ms since epoch
   *   u32       buffer_size
   *   u32       num_segments
   *   u32       segment_size
   *   num_segments x { u8 column, u8 index, u16 reserved, u32 offset }
   *             column/index are 0xFF when the buffer is not split per microcontroller
   *   u16 length + chars, for each of: device, power_mode, hw_context_name
   *   zero padding to an 8-byte boundary
   *   u8[buffer_size] raw debug buffer
   * Segment offsets assume firmware places segments contiguously in ascending
   * microcontroller order, the same assumption the ML Timeline reader makes.
   */
  namespace {
    constexpr char     STATIC_INSTR_MAGIC[8] = {'X', 'D', 'P', 'S', 'I', 'N', 'S', 'T'};
    constexpr uint32_t STATIC_INSTR_VERSION  = 1;
    constexpr size_t   HEADER_SIZE_OFFSET    = 12;
    constexpr uint8_t  UNKNOWN_UC            = 0xFF;

    void appendLE(std::string& buf, uint64_t value, size_t numBytes)
    {
      for (size_t i = 0; i < numBytes; i++) {
        buf.push_back(static_cast<char>((value >> (8 * i)) & 0xFF));
      }
    }

    void appendString(std::string& buf, const std::string& str)
    {
      size_t len = std::min<size_t>(str.size(), 0xFFFF);
      appendLE(buf, len, 2);
      buf.append(str, 0, len);
    }
  }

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
      mSegmentUCs.clear();
      for (auto const &e : activeUCsegmentMap) {
        mSegmentUCs.emplace_back(static_cast<uint8_t>(e.first >> 1), static_cast<uint8_t>(e.first & 1));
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

    std::string binFName;
    if (0 == implId) {
      binFName = "static_instrumentation.bin";
    } else {
      binFName = "static_instrumentation_" + std::to_string(implId) + ".bin";
    }

    uint32_t segmentSzInBytes = mBufSz / mNumBufSegments;
    std::vector<std::pair<uint8_t, uint8_t>> segments = mSegmentUCs;
    if (segments.empty()) {
      segments.emplace_back(UNKNOWN_UC, UNKNOWN_UC);
    }

    uint64_t timeCreated = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::system_clock::now().time_since_epoch()).count());

    std::string header;
    header.append(STATIC_INSTR_MAGIC, sizeof(STATIC_INSTR_MAGIC));
    appendLE(header, STATIC_INSTR_VERSION, 4);
    appendLE(header, 0, 4);  // header_size, patched below
    appendLE(header, timeCreated, 8);
    appendLE(header, mBufSz, 4);
    appendLE(header, segments.size(), 4);
    appendLE(header, segmentSzInBytes, 4);
    for (size_t i = 0; i < segments.size(); i++) {
      header.push_back(static_cast<char>(segments[i].first));
      header.push_back(static_cast<char>(segments[i].second));
      appendLE(header, 0, 2);
      appendLE(header, i * segmentSzInBytes, 4);
    }
    appendString(header, "Client");
    appendString(header, powerMode);
    appendString(header, mHwCtxName);
    while (0 != (header.size() % 8)) {
      header.push_back('\0');
    }

    uint32_t headerSz = static_cast<uint32_t>(header.size());
    for (size_t i = 0; i < 4; i++) {
      header[HEADER_SIZE_OFFSET + i] = static_cast<char>((headerSz >> (8 * i)) & 0xFF);
    }

    std::ofstream binOut(binFName, std::ios::binary);
    if (!binOut.is_open()) {
      std::stringstream errMsg;
      errMsg << "Unable to open " << binFName << " for writing Static Instrumentation debug buffer." << std::endl;
      xrt_core::message::send(xrt_core::message::severity_level::warning, "XRT", errMsg.str());
      mResultBOHolder.reset(nullptr);
      return;
    }
    binOut.write(header.data(), static_cast<std::streamsize>(header.size()));
    binOut.write(reinterpret_cast<const char*>(ptr), static_cast<std::streamsize>(mBufSz));
    binOut.close();

    std::stringstream msg1;
    msg1 << "Finished writing " << binFName << " (" << headerSz << " byte header + "
         << mBufSz << " byte debug buffer) in StaticInstrumentationClientDevImpl::finishflushDevice." << std::endl;
    xrt_core::message::send(xrt_core::message::severity_level::debug, "XRT", msg1.str());
  
    /* Delete the result BO so that AIE Profile/Debug Plugins, if enabled,
     * can use their own Debug BO to capture their data.
     */
    mResultBOHolder.reset(nullptr);
  }
}
