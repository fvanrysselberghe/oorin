find_package(Threads REQUIRED)

add_library(oorin_plugin MODULE
	oorin_listener.cpp
	stt_client.cpp
)

target_link_libraries(oorin_plugin PRIVATE
	oorin::mumble_plugin_api
	Threads::Threads
)

if(WIN32)
	target_link_libraries(oorin_plugin PRIVATE ws2_32)
endif()

set_target_properties(oorin_plugin PROPERTIES
	CXX_STANDARD 20
	CXX_STANDARD_REQUIRED ON
	CXX_EXTENSIONS OFF

	# Mumble loads the library at runtime; only the MUMBLE_PLUGIN_EXPORT
	# entry points may be visible.
	CXX_VISIBILITY_PRESET hidden
	VISIBILITY_INLINES_HIDDEN ON

	OUTPUT_NAME "oorin_plugin"
	PREFIX ""
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
	LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
)

if(MSVC)
	target_compile_options(oorin_plugin PRIVATE
		/W4
		/permissive-
		/utf-8
		/Zc:__cplusplus
	)
else()
	target_compile_options(oorin_plugin PRIVATE
		-Wall
		-Wextra
		-Wpedantic
	)
endif()

if(OOORIN_WARNINGS_AS_ERRORS)
	if(MSVC)
		target_compile_options(oorin_plugin PRIVATE /WX)
	else()
		target_compile_options(oorin_plugin PRIVATE -Werror)
	endif()
endif()
