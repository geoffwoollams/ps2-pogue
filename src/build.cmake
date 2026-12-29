# How ps2-pogue is built: PCSX2's own CMakeLists.txt is the main one, and reads this file right after its project()
# (CMAKE_PROJECT_Pcsx2_INCLUDE, given by scripts/build.sh). So nothing in PCSX2's build files is patched. For ARM64 it is
# ARMSX2's, a fork of PCSX2: what is the same in both is called PCSX2 here. This file
# - answers for the libraries that only left-out parts need (find_package, add_subdirectory),
# - takes those parts out of PCSX2's two targets once they are made, and
# - adds the program itself.
# POGUE_SRC is this folder, POGUE_OVERLAY pogue-overlay's.

if(EXISTS ${CMAKE_SOURCE_DIR}/pcsx2/arm64/iR5900-arm64.cpp)
  set(POGUE_ARMSX2 TRUE)
  add_library(libretro-headers INTERFACE IMPORTED GLOBAL)
endif()

# ---- libraries of parts that are left out
set(POGUE_NO_PACKAGE JPEG WebP Freetype plutovg plutosvg CURL PCAP FFMPEG Fontconfig X11 ECM Wayland Libbacktrace PkgConfig Vtune Shaderc)
foreach(name JPEG::JPEG WebP::libwebp Freetype::Freetype plutovg::plutovg plutosvg::plutosvg CURL::libcurl PCAP::PCAP
    X11::X11 X11::Xrandr X11::Xi PkgConfig::LIBUDEV Wayland::Egl Wayland::Client Fontconfig::Fontconfig rcheevos discord-rpc)
  add_library(${name} INTERFACE IMPORTED GLOBAL)
endforeach()
macro(find_package name)
  if("${name}" IN_LIST POGUE_NO_PACKAGE)
    set(${name}_FOUND TRUE)
  else()
    _find_package(${name} ${ARGN})
  endif()
endmacro()
set(X11_Xrandr_FOUND TRUE)
macro(pkg_check_modules)
endmacro()
macro(pkg_search_module)
endmacro()
function(add_subdirectory folder)
  if(folder MATCHES "^3rdparty/(rcheevos|discord-rpc|cubeb|libretro)$" OR folder MATCHES "^pcsx2-")
    return()
  endif()
  _add_subdirectory(${folder} ${ARGN})
endfunction()
# PCSX2 sets options for these two, so they have to be libraries of its own making
file(WRITE ${CMAKE_BINARY_DIR}/pogue/nothing.c "")
add_library(cubeb STATIC EXCLUDE_FROM_ALL ${CMAKE_BINARY_DIR}/pogue/nothing.c)
add_library(speex STATIC EXCLUDE_FROM_ALL ${CMAKE_BINARY_DIR}/pogue/nothing.c)

# shaderc, linked in rather than loaded: the functions PCSX2 looks for in the library are given to it by left_out.cpp
add_library(Shaderc::shaderc_shared INTERFACE IMPORTED GLOBAL)
set(POGUE_LIBRARIES /usr/local/lib)
if(CMAKE_CROSSCOMPILING)
  set(POGUE_LIBRARIES /usr/local/aarch64/lib)
endif()

# ---- the menu and the title bar
set(POGUE_OVERLAY_DEMO OFF)
_add_subdirectory(${POGUE_OVERLAY} ${CMAKE_BINARY_DIR}/pogue-overlay)

# ---- parts that are left out
set(POGUE_NO_COMMON CrashHandler.cpp DynamicLibrary.cpp Image.cpp HTTPDownloader.cpp HTTPDownloaderCurl.cpp WindowInfo.cpp Linux/LnxMisc.cpp)
set(POGUE_NO_PCSX2 Achievements.cpp GameList.cpp GSDumpReplayer.cpp Hotkeys.cpp PINE.cpp GS/GSCapture.cpp
  CDVD/CDVDdiscReader.cpp CDVD/CDVDdiscThread.cpp CDVD/Linux/DriveUtility.cpp CDVD/Linux/IOCtlSrc.cpp
  DEV9/pcap_io.cpp USB/usb-eyetoy/cam-jpeg.cpp USB/usb-eyetoy/cam-linux.cpp USB/usb-mic/audiodev-cubeb.cpp
  ImGui/FullscreenUI.cpp ImGui/FullscreenUI_Settings.cpp ImGui/ImGuiFullscreen.cpp ImGui/ImGuiManager.cpp ImGui/ImGuiOverlays.cpp
  Input/InputManager.cpp Input/InputSource.cpp Input/SDLInputSource.cpp Host/CubebAudioStream.cpp)
if(POGUE_ARMSX2)
  list(REMOVE_ITEM POGUE_NO_PCSX2 GS/GSCapture.cpp)
  file(GLOB more RELATIVE ${CMAKE_SOURCE_DIR}/pcsx2 ${CMAKE_SOURCE_DIR}/pcsx2/ImGui/*.cpp ${CMAKE_SOURCE_DIR}/pcsx2/Catalog/*.cpp)
  list(FILTER more EXCLUDE REGEX "HttpTransport(None|WinHTTP)")
  list(APPEND POGUE_NO_PCSX2 ${more} Arcade/ArcadeSetup.cpp SIO/Memcard/MemcardBackup.cpp Autosave.cpp
    GS/Renderers/Vulkan/VKLibretro.cpp DEV9/ACSanwaPrinter.cpp)
  list(REMOVE_DUPLICATES POGUE_NO_PCSX2)
endif()
# pogue_leave_out("TARGET;..." SOURCE...): each from whichever target has it
function(pogue_leave_out targets)
  foreach(source IN LISTS ARGN)
    set(found FALSE)
    foreach(target IN LISTS targets)
      get_target_property(sources ${target} SOURCES)
      if(source IN_LIST sources)
        list(REMOVE_ITEM sources ${source})
        set_target_properties(${target} PROPERTIES SOURCES "${sources}")
        set(found TRUE)
      endif()
    endforeach()
    if(NOT found)
      message(FATAL_ERROR "PCSX2 has no ${source} to leave out: it changed")
    endif()
  endforeach()
endfunction()

# ---- at the end of PCSX2's CMakeLists.txt
function(pogue_program)
  pogue_leave_out(common ${POGUE_NO_COMMON})
  # With link-time optimisation it has some of its sources in a target of their own
  set(core PCSX2)
  if(TARGET PCSX2_LTO)
    list(APPEND core PCSX2_LTO)
  endif()
  pogue_leave_out("${core}" ${POGUE_NO_PCSX2} USB/usb-eyetoy/cam-linux.h)

  # Only for keeping the screen on, which SDL does here
  foreach(property LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
    get_target_property(libraries common ${property})
    list(FILTER libraries EXCLUDE REGEX "dbus")
    set_target_properties(common PROPERTIES ${property} "${libraries}")
  endforeach()

  # Its built-in font is enough for the frame rate: no FreeType (font.cpp)
  get_target_property(sources imgui SOURCES)
  list(FILTER sources EXCLUDE REGEX "imgui_(freetype|draw)")
  set_target_properties(imgui PROPERTIES SOURCES "${sources}")

  file(GLOB sources CONFIGURE_DEPENDS ${POGUE_SRC}/*.cpp ${POGUE_SRC}/*.c)
  add_executable(ps2-pogue ${sources} ${CMAKE_SOURCE_DIR}/pcsx2/USB/usb-eyetoy/cam-noop.cpp)
  set_target_properties(ps2-pogue PROPERTIES DISABLE_PRECOMPILE_HEADERS ON)
  target_compile_definitions(ps2-pogue PRIVATE PS2_POGUE_VERSION="${PS2_POGUE_VERSION}" $<$<BOOL:${POGUE_ARMSX2}>:POGUE_ARMSX2>)
  target_include_directories(ps2-pogue PRIVATE ${CMAKE_SOURCE_DIR}/3rdparty/imgui/src)
  target_include_directories(PCSX2_FLAGS INTERFACE ${CMAKE_SOURCE_DIR}/3rdparty/discord-rpc/include)
  if(POGUE_ARMSX2)
    # (as it does by itself when it finds a shaderc to link in)
    target_compile_definitions(PCSX2_FLAGS INTERFACE ARMSX2_LINK_SHADERC)
    target_include_directories(PCSX2_FLAGS INTERFACE ${POGUE_LIBRARIES}/../include)
  endif()
  # std::filesystem and std::string of our own may throw; PCSX2 never sees one
  target_compile_options(ps2-pogue PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fexceptions>)
  target_link_libraries(ps2-pogue PRIVATE PCSX2_FLAGS PCSX2 pogue-overlay-sdl3 pogue-update ${POGUE_LIBRARIES}/libshaderc_combined.a ${CMAKE_DL_LIBS})
  target_link_options(ps2-pogue PRIVATE -fuse-ld=lld -static-libstdc++ -Wl,--gc-sections -Wl,--error-limit=0 -Wl,-z,relro,-z,now)
endfunction()
add_compile_options(-ffunction-sections -fdata-sections)
cmake_language(DEFER CALL pogue_program)
