cmake_minimum_required(VERSION 3.20)
project(TreasureTrackWasm LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(EMSCRIPTEN)
    set(OCV_WASM_DIR "F:/TreasureTrack-Web/deps/opencv-wasm-install")
    add_executable(treasuretrack_wasm
        wasm_bridge.cpp
        matcher_engine.cpp
    )
    target_include_directories(treasuretrack_wasm PRIVATE "${OCV_WASM_DIR}/include/opencv4")
    target_link_libraries(treasuretrack_wasm PRIVATE
        "${OCV_WASM_DIR}/lib/libopencv_calib3d.a"
        "${OCV_WASM_DIR}/lib/libopencv_features2d.a"
        "${OCV_WASM_DIR}/lib/libopencv_flann.a"
        "${OCV_WASM_DIR}/lib/libopencv_imgproc.a"
        "${OCV_WASM_DIR}/lib/libopencv_core.a"
        "${OCV_WASM_DIR}/lib/opencv4/3rdparty/libzlib.a"
    )
    target_compile_options(treasuretrack_wasm PRIVATE -O3)
    target_link_options(treasuretrack_wasm PRIVATE
        -O3
        "-sMODULARIZE=1"
        "-sEXPORT_ES6=1"
        "-sEXPORT_NAME=createTreasureTrackModule"
        "-sENVIRONMENT=web,worker,node"
        "-sALLOW_MEMORY_GROWTH=1"
        "-sINITIAL_MEMORY=33554432"
        "-sMAXIMUM_MEMORY=536870912"
        "-sEXPORTED_FUNCTIONS=['_malloc','_free','_tt_init_database','_tt_database_count','_tt_match_rgba']"
        "-sEXPORTED_RUNTIME_METHODS=['UTF8ToString','HEAPU8']"
        "-sNO_FILESYSTEM=1"
        "-sDISABLE_EXCEPTION_CATCHING=0"
    )
else()
    set(OpenCV_STATIC ON)
    find_package(OpenCV REQUIRED COMPONENTS core imgproc imgcodecs features2d calib3d flann)
    add_executable(index_builder
        index_builder.cpp
        matcher_engine.cpp
    )
    target_include_directories(index_builder PRIVATE
        "F:/TreasureTrack/third_party"
        ${OpenCV_INCLUDE_DIRS}
    )
    target_link_libraries(index_builder PRIVATE ${OpenCV_LIBS})
    target_compile_options(index_builder PRIVATE -O2)
    if(MINGW)
        target_link_options(index_builder PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
endif()
