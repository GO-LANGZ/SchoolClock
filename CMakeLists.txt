cmake_minimum_required(VERSION 3.21)

# 版本号只在这里改：关于页、exe 文件属性、日志、天气请求的 User-Agent 都取它
project(SchoolClock VERSION 2.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Network Svg Widgets)
# 自动更新解压 zip 用 Qt 自带的 QZipReader（QtCore 私有 API；CI 与本机是同一版 Qt 6.10.1）
set(QT_NO_PRIVATE_MODULE_WARNING ON)
find_package(Qt6 REQUIRED COMPONENTS CorePrivate)

# 只给自检用的构建打开：允许用环境变量把“检查更新”指向本地模拟服务器、假装成旧版本
option(SCHOOLCLOCK_UPDATE_TEST "Allow SCHOOLCLOCK_UPDATE_API / SCHOOLCLOCK_FAKE_VERSION overrides" OFF)

add_subdirectory(third_party/tyme)

qt_add_executable(SchoolClock WIN32
    src/main.cpp
    src/clock_widget.h
    src/clock_widget.cpp
    src/clock_glyphs.h
    src/clock_glyphs.cpp
    src/schedule.h
    src/schedule.cpp
    src/schedule_editor.h
    src/schedule_editor.cpp
    src/appsettings.h
    src/appsettings.cpp
    src/autostart.h
    src/autostart.cpp
    src/highpriority.h
    src/highpriority.cpp
    src/scheduleswap.h
    src/scheduleswap.cpp
    src/settings_dialog.h
    src/settings_dialog.cpp
    src/timesync.h
    src/timesync.cpp
    src/liquid_glass_widget.h
    src/liquid_glass_widget.cpp
    src/spring.h
    src/glass_backdrop.h
    src/glass_backdrop.cpp
    src/live_capture.h
    src/live_capture.cpp
    src/liquid_lens.h
    src/liquid_lens.cpp
    src/glass_widgets.h
    src/glass_widgets.cpp
    src/glass_calendar.h
    src/glass_calendar.cpp
    src/glass_menu.h
    src/glass_menu.cpp
    src/logger.h
    src/logger.cpp
    src/weather.h
    src/weather.cpp
    src/i18n.h
    src/i18n.cpp
    src/flags.h
    src/flags.cpp
    src/clickfade_hook.h
    src/clickfade_hook.cpp
    src/contrast_ink.h
    src/contrast_ink.cpp
    src/particle_exit.h
    src/particle_exit.cpp
    src/particle_burst.h
    src/particle_burst.cpp
    src/icon_egg.h
    src/icon_egg.cpp
    src/updater.h
    src/updater.cpp
)

# move.png、chevron（调休下拉箭头）、程序图标内嵌进可执行文件，避免构建时复制文件
qt_add_resources(SchoolClock "assets"
    PREFIX "/"
    FILES assets/move.svg
           assets/flags/cn.svg
           assets/flags/hk.svg
           assets/flags/tw.svg
           assets/flags/gb.svg
           assets/chevron-down.png
           assets/chevron-down-hover.png
           assets/icon/app_16.png
           assets/icon/app_24.png
           assets/icon/app_32.png
           assets/icon/app_48.png
           assets/icon/app_64.png
           assets/icon/app_128.png
           assets/icon/app_256.png
)

target_link_libraries(SchoolClock PRIVATE Qt6::Network Qt6::Svg Qt6::Widgets Qt6::CorePrivate tyme)
target_compile_definitions(SchoolClock PRIVATE SCHOOLCLOCK_VERSION="${PROJECT_VERSION}")
if(SCHOOLCLOCK_UPDATE_TEST)
    target_compile_definitions(SchoolClock PRIVATE SCHOOLCLOCK_UPDATE_TEST)
endif()

if(WIN32)
    # 设置窗口的实时玻璃：DXGI 桌面复制（取帧线程）
    target_link_libraries(SchoolClock PRIVATE d3d11 dxgi)
    # exe 图标（assets/app.ico，多尺寸 16~256）+ 版本信息（资源管理器“属性 → 详细信息”）。
    # app.rc 由 app.rc.in 按项目版本号生成；资源编译器在 assets 目录里找 app.ico
    configure_file(assets/app.rc.in "${CMAKE_CURRENT_BINARY_DIR}/app.rc" @ONLY)
    target_sources(SchoolClock PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/app.rc")
    set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/app.rc" APPEND PROPERTY INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/assets")
endif()
