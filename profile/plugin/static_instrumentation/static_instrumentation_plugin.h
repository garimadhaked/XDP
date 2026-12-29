// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Advanced Micro Devices, Inc. All rights reserved

#ifndef XDP_STATIC_INSTRUMENTATION_PLUGIN_H
#define XDP_STATIC_INSTRUMENTATION_PLUGIN_H

#include "xdp/profile/plugin/vp_base/vp_base_plugin.h"

#include <map>

namespace xdp {

  class StaticInstrumentationImpl;

  class StaticInstrumentationPlugin : public XDPPlugin
  {
    public:

    StaticInstrumentationPlugin();
    ~StaticInstrumentationPlugin();

    void updateDevice(void* hwCtxImpl);
    void finishflushDevice(void* hwCtxImpl);
    void writeAll(bool openNewFiles);

    virtual void broadcast(VPDatabase::MessageType, void*);

    static bool alive();

    private:
    static bool live;

    uint32_t mBufSz;
    uint64_t mNextImplId;
    std::map<void* /*hwCtxImpl*/,
             std::pair<uint64_t /* implId */, std::unique_ptr<StaticInstrumentationImpl>>> mMultiImpl;
  };

} // end namespace xdp

#endif
