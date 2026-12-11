# tyme4cpp —— 6tail 的农历/节气库（仅编译所需源文件）
add_library(tyme STATIC
    tyme.cpp
    util.cpp
)

target_include_directories(tyme PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(tyme PUBLIC cxx_std_17)

if(MSVC)
    target_compile_options(tyme PRIVATE /utf-8 /w)
else()
    target_compile_options(tyme PRIVATE -w)
endif()
