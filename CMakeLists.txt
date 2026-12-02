cmake_minimum_required(VERSION 3.24)
project(caramel_octane VERSION 0.1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---------------------------------------------------------------------------
# Find framework
# ---------------------------------------------------------------------------
find_package(Caramel CONFIG REQUIRED)

# ---------------------------------------------------------------------------
# Header-only library target
# ---------------------------------------------------------------------------
add_library(caramel_octane INTERFACE)
target_include_directories(caramel_octane INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(caramel_octane INTERFACE Caramel::caramel)
target_compile_options(caramel_octane INTERFACE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra>
)

add_library(Caramel::octane ALIAS caramel_octane)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
include(CTest)
if(BUILD_TESTING)
    add_executable(octane_unit tests/octane.cpp)
    target_link_libraries(octane_unit PRIVATE caramel_octane)
    target_compile_options(octane_unit PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra>
    )
    add_test(NAME octane_unit COMMAND octane_unit)
endif()

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
install(TARGETS caramel_octane EXPORT CaramelOctaneTargets)
install(DIRECTORY include/ DESTINATION include)
install(EXPORT CaramelOctaneTargets
    NAMESPACE Caramel::
    DESTINATION lib/cmake/CaramelOctane
)
