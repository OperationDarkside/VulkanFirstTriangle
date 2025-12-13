cmake_minimum_required(VERSION 3.15)
project(VulkanCube VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Output directories
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

# Find Vulkan
find_package(Vulkan REQUIRED)

# Find or fetch GLFW
find_package(glfw3 QUIET)
if(NOT glfw3_FOUND)
    message(STATUS "GLFW not found, fetching from GitHub...")
    include(FetchContent)
    FetchContent_Declare(
        glfw
        GIT_REPOSITORY https://github.com/glfw/glfw.git
        GIT_TAG 3.4
    )
    set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(glfw)
endif()

# Fetch volk
include(FetchContent)
FetchContent_Declare(
    volk
    GIT_REPOSITORY https://github.com/zeux/volk.git
    GIT_TAG vulkan-sdk-1.3.296.0
)
FetchContent_MakeAvailable(volk)

# Fetch vk-bootstrap
FetchContent_Declare(
    vk-bootstrap
    GIT_REPOSITORY https://github.com/charles-lunarg/vk-bootstrap.git
    GIT_TAG v1.3.296
)
FetchContent_MakeAvailable(vk-bootstrap)

# Fetch VMA
FetchContent_Declare(
    vma
    GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
    GIT_TAG v3.1.0
)
FetchContent_MakeAvailable(vma)

# Fetch stb (for image loading)
FetchContent_Declare(
    stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG master
)
FetchContent_MakeAvailable(stb)

# Fetch GLM (Mathematics)
FetchContent_Declare(
    glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG 1.0.1
)
FetchContent_MakeAvailable(glm)

# Create executable
add_executable(${PROJECT_NAME} 
    main.cpp
)

# Link libraries
target_link_libraries(${PROJECT_NAME} PRIVATE
    glfw
    volk::volk
    vk-bootstrap::vk-bootstrap
    GPUOpen::VulkanMemoryAllocator
    Vulkan::Vulkan
    glm::glm
)

# Include directories
target_include_directories(${PROJECT_NAME} PRIVATE
    ${Vulkan_INCLUDE_DIRS}
    ${stb_SOURCE_DIR}
)

# Compile shaders
find_program(GLSLC glslc HINTS 
    $ENV{VULKAN_SDK}/Bin
    $ENV{VULKAN_SDK}/bin
)

if(NOT GLSLC)
    message(FATAL_ERROR "glslc not found! Make sure Vulkan SDK is installed and VULKAN_SDK environment variable is set.")
endif()

set(SHADER_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(SHADER_BINARY_DIR ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/shaders)

file(MAKE_DIRECTORY ${SHADER_BINARY_DIR})

# For MSVC multi-config generators, also create config-specific directories
if(MSVC)
    foreach(CONFIG ${CMAKE_CONFIGURATION_TYPES})
        file(MAKE_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${CONFIG}/shaders)
    endforeach()
endif()

# Shader compilation function
function(add_shader TARGET SHADER)
    get_filename_component(SHADER_NAME ${SHADER} NAME)
    set(SHADER_SOURCE ${SHADER_SOURCE_DIR}/${SHADER})
    set(SHADER_OUTPUT ${SHADER_BINARY_DIR}/${SHADER_NAME}.spv)

    add_custom_command(
        OUTPUT ${SHADER_OUTPUT}
        COMMAND ${GLSLC} ${SHADER_SOURCE} -o ${SHADER_OUTPUT}
        DEPENDS ${SHADER_SOURCE}
        COMMENT "Compiling shader: ${SHADER_NAME}"
        VERBATIM
    )
    
    # For MSVC, also copy to config-specific directories (Debug/Release)
    if(MSVC)
        foreach(CONFIG ${CMAKE_CONFIGURATION_TYPES})
            set(CONFIG_SHADER_DIR ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${CONFIG}/shaders)
            add_custom_command(
                OUTPUT ${CONFIG_SHADER_DIR}/${SHADER_NAME}.spv
                COMMAND ${CMAKE_COMMAND} -E copy ${SHADER_OUTPUT} ${CONFIG_SHADER_DIR}/${SHADER_NAME}.spv
                DEPENDS ${SHADER_OUTPUT}
                COMMENT "Copying shader to ${CONFIG}: ${SHADER_NAME}"
                VERBATIM
            )
            target_sources(${TARGET} PRIVATE ${CONFIG_SHADER_DIR}/${SHADER_NAME}.spv)
        endforeach()
    endif()
    
    set_source_files_properties(${SHADER_OUTPUT} PROPERTIES GENERATED TRUE)
    target_sources(${TARGET} PRIVATE ${SHADER_OUTPUT})
endfunction()

# Add shaders
add_shader(${PROJECT_NAME} cube.vert)
add_shader(${PROJECT_NAME} cube.frag)

# Copy texture to binary directory
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/block.png ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/block.png COPYONLY)

# For MSVC, copy to config-specific directories
if(MSVC)
    foreach(CONFIG ${CMAKE_CONFIGURATION_TYPES})
        configure_file(${CMAKE_CURRENT_SOURCE_DIR}/block.png ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${CONFIG}/block.png COPYONLY)
    endforeach()
endif()

# Platform-specific settings
if(WIN32)
    # Windows: Keep console window for debugging
elseif(UNIX AND NOT APPLE)
    # Linux: Link additional libraries
    target_link_libraries(${PROJECT_NAME} PRIVATE
        ${CMAKE_DL_LIBS}
        pthread
    )
endif()

# Compiler warnings
if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /W4)
else()
    target_compile_options(${PROJECT_NAME} PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Print configuration info
message(STATUS "==========================================")
message(STATUS "Vulkan Cube Configuration")
message(STATUS "==========================================")
message(STATUS "Vulkan SDK: ${Vulkan_INCLUDE_DIRS}")
message(STATUS "glslc: ${GLSLC}")
message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "C++ standard: ${CMAKE_CXX_STANDARD}")
message(STATUS "==========================================")

# Installation (optional)
install(TARGETS ${PROJECT_NAME} DESTINATION bin)
install(DIRECTORY ${SHADER_BINARY_DIR} DESTINATION bin)
install(FILES block.png DESTINATION bin)