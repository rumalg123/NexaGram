# This file is part of Telegram Desktop,
# the official desktop application for the Telegram messaging service.
#
# For license and copyright information please follow this link:
# https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL

add_executable(test_bulk_member_policy)
init_non_host_target(test_bulk_member_policy "(tests)")

target_include_directories(test_bulk_member_policy PRIVATE ${src_loc})
nice_target_sources(test_bulk_member_policy ${src_loc}
PRIVATE
    api/api_bulk_member_policy.h
    tests/test_bulk_member_policy.cpp
)
target_link_libraries(test_bulk_member_policy PRIVATE desktop-app::external_qt)
set_target_properties(test_bulk_member_policy PROPERTIES
    EXCLUDE_FROM_ALL TRUE
    EXCLUDE_FROM_DEFAULT_BUILD TRUE
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/test_bulk_member_policy
)
