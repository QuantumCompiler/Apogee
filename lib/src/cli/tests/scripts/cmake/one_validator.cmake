# There is exactly one JSON Schema validator, and it lives in
# business/agentloop/structured.cpp (59h).
#
# Structured output reaches every door -- `complete --json-schema`, a
# machine-mode `user` line's `schema`, the OpenAI door's `response_format`,
# `analyze`'s agents -- and each must hold an answer to its schema the same
# way: the same extractor, the same draft-07 validator, the same one
# correction. A door that grew its own validator would check answers by
# another rule, and the verdict a client decodes would depend on which door
# it asked. So `nlohmann::json_schema` (the validator, and the include that
# brings it) may appear in that one file; every door calls
# `agentloop::run_structured` and `agentloop::parse_request_schema`.
#
# Comments may name what the rule forbids. It refuses to run against an empty
# source list, and it requires the one file to be seen holding the validator,
# so a moved validator fails rather than passes.

if(NOT DEFINED SOURCE_DIR)
    message(FATAL_ERROR "SOURCE_DIR must be set")
endif()

file(GLOB_RECURSE sources "${SOURCE_DIR}/*.cpp" "${SOURCE_DIR}/*.h")
list(LENGTH sources source_count)
if(source_count EQUAL 0)
    message(FATAL_ERROR "one-validator check found no sources under ${SOURCE_DIR}")
endif()

set(the_one "business/agentloop/structured.cpp")
if(NOT EXISTS "${SOURCE_DIR}/${the_one}")
    message(FATAL_ERROR "the one validator's file ${the_one} is not under ${SOURCE_DIR} -- a "
                        "file that moved must move here too")
endif()

set(offenders "")
set(seen_in_the_one FALSE)
foreach(source IN LISTS sources)
    file(RELATIVE_PATH relative "${SOURCE_DIR}" "${source}")
    file(STRINGS "${source}" lines)
    set(line_number 0)
    foreach(line IN LISTS lines)
        math(EXPR line_number "${line_number} + 1")
        string(STRIP "${line}" stripped)
        if(stripped MATCHES "^(//|/\\*|\\*)")
            continue()
        endif()
        if(line MATCHES "json_schema::json_validator" OR line MATCHES "json-schema\\.hpp")
            if(relative STREQUAL the_one)
                set(seen_in_the_one TRUE)
            else()
                list(APPEND offenders "${relative}:${line_number}: ${stripped}")
            endif()
        endif()
    endforeach()
endforeach()

if(NOT seen_in_the_one)
    message(FATAL_ERROR "one-validator check never saw the validator in ${the_one} -- it moved, "
                        "or the check's pattern is stale; this check is now blind")
endif()

if(offenders)
    string(REPLACE ";" "\n  " pretty "${offenders}")
    message(FATAL_ERROR
        "A second JSON Schema validator is starting:\n  ${pretty}\n"
        "Every door holds an answer to its schema through agentloop::run_structured, and reads a "
        "caller's schema through agentloop::parse_request_schema -- one extractor, one validator, "
        "one correction. Call those instead.")
endif()

message(STATUS "one-validator check: ${source_count} files, one JSON Schema validator - OK")
