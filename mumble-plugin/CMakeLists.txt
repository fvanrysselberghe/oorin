cmake_minimum_required(VERSION 3.21...3.31)

project(oorin_plugin
	VERSION 0.1.0
	DESCRIPTION "Oorin live transcription plugin for Mumble"
	LANGUAGES CXX
)

if(PROJECT_IS_TOP_LEVEL)
	set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

# Mumble's plugin API is header-only. The vendor copy lives in external/mumble,
# and can be overridden for a different checkout.
set(OOORIN_MUMBLE_PLUGIN_INCLUDE_DIR
	"${PROJECT_SOURCE_DIR}/external/mumble/plugins"
	CACHE PATH "Directory containing MumblePlugin.h"
)
if(NOT EXISTS "${OOORIN_MUMBLE_PLUGIN_INCLUDE_DIR}/MumblePlugin.h")
	message(FATAL_ERROR
		"MumblePlugin.h not found in '${OOORIN_MUMBLE_PLUGIN_INCLUDE_DIR}'. "
		"Set OOORIN_MUMBLE_PLUGIN_INCLUDE_DIR to the directory containing it."
	)
endif()

add_library(oorin_mumble_plugin_api INTERFACE)
add_library(oorin::mumble_plugin_api ALIAS oorin_mumble_plugin_api)
target_include_directories(oorin_mumble_plugin_api SYSTEM INTERFACE
	"${OOORIN_MUMBLE_PLUGIN_INCLUDE_DIR}"
)

option(OOORIN_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

add_subdirectory(src)
