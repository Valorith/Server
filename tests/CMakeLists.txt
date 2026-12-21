cmake_minimum_required(VERSION 3.20.0)

add_subdirectory(cppunit)

set(tests_sources
	main.cpp
)

set(tests_headers
	atobool_test.h
	autoskill_util_test.h
	bazaar_test.h
	buyer_buy_lines_repository_test.h
	crash_report_endpoint_test.h
	data_verification_test.h
	eq_limits_test.h
	expedition_lockout_test.h
	expedition_schema_test.h
	fixed_memory_test.h
	fixed_memory_variable_test.h
	hextoi_32_64_test.h
	ipc_mutex_test.h
	live_positions_test.h
	spire_zone_start_test.h
	memory_mapped_file_test.h
	resurrection_xp_test.h
	reward_selection_test.h
	string_util_test.h
	skills_util_test.h
	task_state_test.h
	task_class_restriction_test.h
	trader_repository_test.h
)

add_executable(tests ${tests_sources} ${tests_headers})
eqemu_normalize_unix_binary(tests)

target_link_libraries(tests common cppunit)
target_include_directories(tests PRIVATE ..)

install(TARGETS tests RUNTIME DESTINATION ${CMAKE_INSTALL_PREFIX}/bin)

if(MSVC)
	set_target_properties(tests PROPERTIES LINK_FLAGS_RELEASE "/OPT:REF /OPT:ICF")
	target_link_libraries(tests "Ws2_32.lib")
endif()

if(MINGW)
	target_link_libraries(tests "WS2_32")
endif()

if(UNIX)
	target_link_libraries(tests "${CMAKE_DL_LIBS}")
	target_link_libraries(tests "z")
	target_link_libraries(tests "m")
	if(NOT DARWIN)
		target_link_libraries(tests "rt")
	endif()
	target_link_libraries(tests "pthread")
	add_definitions(-fPIC)
endif()

set(EXECUTABLE_OUTPUT_PATH ${PROJECT_BINARY_DIR}/bin)
set_property(TARGET tests PROPERTY FOLDER executables/tests)
