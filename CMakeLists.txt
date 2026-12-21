cmake_minimum_required(VERSION 3.28...3.30)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

project(${_name} VERSION ${_version})

option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" ON)

include(compilerconfig)
include(defaults)
include(helpers)

add_library(${CMAKE_PROJECT_NAME} MODULE)

find_package(libobs REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs)

find_package(obs-frontend-api REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::obs-frontend-api)

# OBS's own Qt, for the docks (and Stream Info's JSON). No Q_OBJECT anywhere, so no moc. Chat+ is
# native Qt too (src/chat/), drawn by hand.
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)

# HTTPS to Twitch, Kick and sindruid.com (sign-in, Stream Info, the Update card). OBS ships libcurl.
find_package(CURL REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE CURL::libcurl)

target_compile_features(${CMAKE_PROJECT_NAME} PRIVATE cxx_std_17)
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
# crypt32: DPAPI (the sign-in, stream keys, the page server's key). ws2_32: the page server and the
# sign-in's way back through 127.0.0.1. shell32, ole32, bcrypt: the updater. dxgi: the GPU list
# Twitch's Enhanced Broadcasting asks for (multistream/multitrack.cpp). winhttp: Chat+'s sockets
# (chat/ws.cpp). mfplat, mfreadwrite, mfuuid, shlwapi: alert sounds that aren't .wav (overlay/audio.cpp).
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE crypt32 ws2_32 shell32 ole32 bcrypt dxgi winhttp sapi mfplat mfreadwrite mfuuid shlwapi)

# src/ and src/core/ for the shared headers; obs-shared/: code shared by the Sintools plugins (Docks
# → Sintools); obs-shared/sintools-chat/: Sintools Chat, the chat engine OBSPETS builds in too, with
# Chat+'s sockets, images and HTTP.
set(SHARED_CHAT "${CMAKE_CURRENT_SOURCE_DIR}/obs-shared/sintools-chat")
target_include_directories(
  ${CMAKE_PROJECT_NAME}
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/core" "${CMAKE_CURRENT_SOURCE_DIR}/obs-shared"
          "${SHARED_CHAT}"
)

target_sources(
  ${CMAKE_PROJECT_NAME}
  PRIVATE
    src/plugin-main.cpp
    src/settings.cpp
    src/settings.hpp
    src/ears.cpp
    src/ears.hpp
    src/automod.cpp
    src/automod.hpp
    src/core/server.cpp
    src/core/server.hpp
    src/core/updater.cpp
    src/core/updater.hpp
    src/chat/chat.cpp
    src/chat/chat.hpp
    src/chat/panel.cpp
    src/chat/panel.hpp
    src/chat/panel_impl.hpp
    src/chat/session.cpp
    src/chat/session_ui.cpp
    src/chat/view.cpp
    src/chat/view.hpp
    src/chat/api.cpp
    src/chat/api.hpp
    src/overlay/overlay.cpp
    src/overlay/overlay.hpp
    src/overlay/events.cpp
    src/overlay/events.hpp
    src/overlay/provider.cpp
    src/overlay/provider.hpp
    src/overlay/paint.cpp
    src/overlay/paint.hpp
    src/overlay/sources.hpp
    src/overlay/alert-source.cpp
    src/overlay/alerts.hpp
    src/overlay/audio.cpp
    src/overlay/audio.hpp
    src/overlay/tts-spam.cpp
    src/overlay/tts-spam.hpp
    src/tips/tips.cpp
    src/tips/tips.hpp
    src/tts/tts.cpp
    src/tts/tts.hpp
    src/hex/hex.hpp
    src/hex/backdrop.cpp
    src/hex/wave.cpp
    src/themes/themes.hpp
    src/themes/themes.cpp
    src/themes/ink.cpp
    src/directmic/directmic.cpp
    src/directmic/directmic.hpp
    src/screen/mod.cpp
    src/screen/mod.hpp
    src/screen/screen.cpp
    src/screen/screen.hpp
    src/share/proto.hpp
    src/share/share.cpp
    src/share/share.hpp
    src/ads/dock.cpp
    src/ads/dock.hpp
    src/activity/activity.cpp
    src/activity/activity.hpp
    src/activity/collect.cpp
    src/activity/collect.hpp
    src/activity/dock.cpp
    src/activity/dock.hpp
    src/goals/goals.cpp
    src/goals/goals.hpp
    src/goals/source.cpp
    src/goals/dock.cpp
    src/goals/dock.hpp
    src/stats/stats.cpp
    src/stats/stats.hpp
    src/stats/internal.hpp
    src/stats/paint.cpp
    src/stats/source.cpp
    src/youtube/youtube.cpp
    src/youtube/youtube.hpp
    src/streaminfo/service.cpp
    src/streaminfo/service.hpp
    src/streaminfo/dock.cpp
    src/streaminfo/dock.hpp
    src/streaminfo/secret.cpp
    src/streaminfo/secret.hpp
    src/streaminfo/loopback.cpp
    src/streaminfo/loopback.hpp
    src/multistream/targets.cpp
    src/multistream/targets.hpp
    src/multistream/dock.cpp
    src/multistream/dock.hpp
    src/multistream/multitrack.cpp
    src/multistream/multitrack.hpp
    src/multistream/secret.cpp
    src/multistream/secret.hpp
    ${SHARED_CHAT}/util.cpp
    ${SHARED_CHAT}/util.hpp
    ${SHARED_CHAT}/net.cpp
    ${SHARED_CHAT}/net.hpp
    ${SHARED_CHAT}/yt-web.cpp
    ${SHARED_CHAT}/yt-web.hpp
    ${SHARED_CHAT}/async.cpp
    ${SHARED_CHAT}/async.hpp
    ${SHARED_CHAT}/ws.cpp
    ${SHARED_CHAT}/ws.hpp
    ${SHARED_CHAT}/msg.hpp
    ${SHARED_CHAT}/twitch.cpp
    ${SHARED_CHAT}/kick.cpp
    ${SHARED_CHAT}/kick.hpp
    ${SHARED_CHAT}/images.cpp
    ${SHARED_CHAT}/images.hpp
    ${SHARED_CHAT}/gfx.cpp
    ${SHARED_CHAT}/gfx.hpp
    ${SHARED_CHAT}/kit.cpp
    ${SHARED_CHAT}/kit.hpp
    ${SHARED_CHAT}/look.cpp
    ${SHARED_CHAT}/look.hpp
    ${SHARED_CHAT}/account.cpp
    ${SHARED_CHAT}/account.hpp
    ${SHARED_CHAT}/feed.cpp
    ${SHARED_CHAT}/feed.hpp
    ${SHARED_CHAT}/chat-paint.cpp
    ${SHARED_CHAT}/chat-paint.hpp
    ${SHARED_CHAT}/engine.cpp
    ${SHARED_CHAT}/engine.hpp
    ${SHARED_CHAT}/pet-link.hpp
    ${SHARED_CHAT}/mirror.cpp
    ${SHARED_CHAT}/mirror.hpp
)

set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})

# The Share window's own process (src/share/helper/): it owns the window Discord shares, so Discord
# takes only its sound. Plain Win32, D3D11 and WASAPI; the C runtime built in, so it needs nothing
# beside it. It sits next to sintools.dll (tools/package.py puts it in both of the plugin's folders).
add_executable(sintools-share WIN32 src/share/helper/main.cpp src/share/proto.hpp)
target_compile_features(sintools-share PRIVATE cxx_std_17)
target_compile_definitions(sintools-share PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(sintools-share PRIVATE d3d11 dxgi ole32 user32 shell32)
set_property(TARGET sintools-share PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set_target_properties(sintools-share PROPERTIES FOLDER plugins/${_name})
install(TARGETS sintools-share RUNTIME DESTINATION "${_name}")
add_dependencies(${CMAKE_PROJECT_NAME} sintools-share)

# The AI voices' own process (src/tts/helper/): sherpa-onnx (Apache-2.0) and ONNX Runtime (MIT) speak
# the downloaded models there, apart from OBS: their licence stays out of this GPL dll, their DLLs
# can't clash with another plugin's onnxruntime, and a model that crashes can't take OBS down. It
# goes in tts/ (a folder of their own, so OBS never mistakes it for a plugin);
# src/tts/tts.cpp starts it from there. sherpa-onnx's prebuilt package is fetched once and checked.
set(SHERPA_VER 2.0.4)
set(SHERPA_PKG sherpa-onnx-v${SHERPA_VER}-win-x64-shared-MT-Release-lib)
set(SHERPA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.deps/${SHERPA_PKG}")
if(NOT EXISTS "${SHERPA_DIR}/lib/sherpa-onnx-c-api.lib" OR NOT EXISTS "${SHERPA_DIR}/include/sherpa-onnx/c-api/c-api.h")
  file(
    DOWNLOAD "https://github.com/k2-fsa/sherpa-onnx/releases/download/v${SHERPA_VER}/${SHERPA_PKG}.tar.bz2"
    "${CMAKE_CURRENT_SOURCE_DIR}/.deps/${SHERPA_PKG}.tar.bz2"
    EXPECTED_HASH SHA256=895a0160132486804490370626028fc97eac9c2fa3fcf6284b838ebbe4d15050
    SHOW_PROGRESS
  )
  file(ARCHIVE_EXTRACT INPUT "${CMAKE_CURRENT_SOURCE_DIR}/.deps/${SHERPA_PKG}.tar.bz2" DESTINATION "${CMAKE_CURRENT_SOURCE_DIR}/.deps")
  # (the package has the libraries; the C API's header is the same tag's)
  file(
    DOWNLOAD "https://raw.githubusercontent.com/k2-fsa/sherpa-onnx/v${SHERPA_VER}/sherpa-onnx/c-api/c-api.h"
    "${SHERPA_DIR}/include/sherpa-onnx/c-api/c-api.h"
    EXPECTED_HASH SHA256=584fab7e0a2e5efc2655fcf181f5949bf2fb506fbec0994c042cdf57b3ed277b
  )
  file(REMOVE "${CMAKE_CURRENT_SOURCE_DIR}/.deps/${SHERPA_PKG}.tar.bz2")
endif()

add_executable(
  sintools-tts
  src/tts/helper/main.cpp
  src/tts/helper/frontend.cpp
  src/tts/helper/frontend.hpp
  src/tts/helper/sintools-tts.manifest
)
target_compile_features(sintools-tts PRIVATE cxx_std_17)
target_compile_definitions(sintools-tts PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(sintools-tts PRIVATE /utf-8)
target_include_directories(sintools-tts PRIVATE "${SHERPA_DIR}/include")
target_link_libraries(sintools-tts PRIVATE "${SHERPA_DIR}/lib/sherpa-onnx-c-api.lib" shell32 delayimp)
# The two DLLs aren't installed: they'd take the installer past the 25 MiB the site can serve. The
# first AI voice downloads them, with the English dictionaries (data/tts/catalog.json "runtime"), and sintools-tts loads them from
# there, so sherpa-onnx is delay-loaded. A build keeps copies beside the exe, for tools/tts/*.py.
target_link_options(sintools-tts PRIVATE "/DELAYLOAD:sherpa-onnx-c-api.dll")
set_property(TARGET sintools-tts PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
# built into <config>/tts/, beside its DLLs, as it's installed
set_target_properties(
  sintools-tts
  PROPERTIES FOLDER plugins/${_name} RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/tts"
)
set(SHERPA_DLLS "${SHERPA_DIR}/lib/sherpa-onnx-c-api.dll" "${SHERPA_DIR}/lib/onnxruntime.dll")
add_custom_command(
  TARGET sintools-tts
  POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${SHERPA_DLLS} "$<TARGET_FILE_DIR:sintools-tts>"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/src/tts/helper/THIRD-PARTY.txt" "$<TARGET_FILE_DIR:sintools-tts>"
)
install(TARGETS sintools-tts RUNTIME DESTINATION "${_name}/tts")
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/src/tts/helper/THIRD-PARTY.txt" DESTINATION "${_name}/tts")
add_dependencies(${CMAKE_PROJECT_NAME} sintools-tts)
