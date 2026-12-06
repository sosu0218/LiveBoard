# LiveBoard — CMakeLists.txt
# 対象: Beat Saber 1.40.8_7379 / Quest (Android, arm64) / C++20
# 成果物: libliveboard.so
#
# HelloSos との違い: フック (beatsaber-hook) とゲームの部品の設計図
# (bs-cordl) を使うので、依存の CMake を extern/cmake.cmake から取り込む。
# HelloSos で paper2/fmt が壊れたのは紙ログ (paper2) を巻き込んだせいで、
# 今回は paper2 を入れていない (ログは Android 標準の logcat に直接出す)。
# もし初回ビルドでヘッダーが見つからなければ、ログを見て直すこと。

cmake_minimum_required(VERSION 3.21)
project(liveboard)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT DEFINED MOD_ID)
    set(MOD_ID "liveboard")
endif()
if(NOT DEFINED MOD_VERSION)
    set(MOD_VERSION "0.1.0")
endif()

add_library(liveboard SHARED
    src/main.cpp
)

target_compile_definitions(liveboard PRIVATE
    ID="${MOD_ID}"
    VERSION="${MOD_VERSION}"
)

target_include_directories(liveboard PRIVATE
    include
    ${CMAKE_CURRENT_SOURCE_DIR}/extern/includes
)

# 依存 (beatsaber-hook / bs-cordl / scotland2) の設定を取り込む。
# qpm restore が extern/cmake.cmake を作る。
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/extern/cmake.cmake)
    include(${CMAKE_CURRENT_SOURCE_DIR}/extern/cmake.cmake)
endif()

# Android 標準のログ (logcat) 用ライブラリだけリンクする。
target_link_libraries(liveboard PRIVATE log)

# 出力名を libliveboard.so にする (mod.json の modFiles と一致させる)。
set_target_properties(liveboard PROPERTIES
    OUTPUT_NAME "liveboard"
    PREFIX "lib"
    SUFFIX ".so"
)
