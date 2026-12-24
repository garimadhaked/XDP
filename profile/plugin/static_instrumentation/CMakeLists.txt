# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Advanced Micro Devices, Inc.  All rights reserved.
#

# ========================================================================================
# This builds the Static Instrumentation plugin.
# It is currently built for Client on Windows and Linux.
# ========================================================================================

if (XDP_CLIENT_BUILD_CMAKE STREQUAL "yes")
  set(IMPL_DIR "${PROFILE_DIR}/plugin/static_instrumentation/clientDev")
endif()

file(GLOB STATIC_INSTRUMENTATION_PLUGIN_FILES
  "${PROFILE_DIR}/plugin/static_instrumentation/*.h"
  "${PROFILE_DIR}/plugin/static_instrumentation/*.cpp"
  "${IMPL_DIR}/*.h"
  "${IMPL_DIR}/*.cpp"
)

if (XDP_CLIENT_BUILD_CMAKE STREQUAL "yes")
  xrt_configure_version_file(xdp_static_instrumentation_plugin SHARED)
  add_library(xdp_static_instrumentation_plugin SHARED xdp_static_instrumentation_plugin-version.rc ${STATIC_INSTRUMENTATION_PLUGIN_FILES})
  add_dependencies(xdp_static_instrumentation_plugin xdp_core xrt_coreutil)

  target_link_libraries(xdp_static_instrumentation_plugin PRIVATE xdp_core xrt_coreutil)

  target_compile_definitions(xdp_static_instrumentation_plugin PRIVATE XDP_CLIENT_BUILD=1)

  set_target_properties(xdp_static_instrumentation_plugin PROPERTIES VERSION ${XRT_VERSION_STRING} SOVERSION ${XRT_SOVERSION})

  install (TARGETS xdp_static_instrumentation_plugin
    RUNTIME DESTINATION ${XDP_PLUGIN_INSTALL_DIR} COMPONENT ${XRT_COMPONENT}
    LIBRARY DESTINATION ${XDP_PLUGIN_INSTALL_DIR} COMPONENT ${XRT_COMPONENT} ${XRT_NAMELINK_SKIP}
  )

endif()
