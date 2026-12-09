# There is exactly one role-resolution chain, and it lives in harness/roles.cpp.
#
# **Two copies of this logic come to disagree.** A CLI and an HTTP admin plane
# that each grow their own chain run a request on one backend from the terminal
# and another over HTTP. The fix is one exported function both call. Apogee
# starts from that fix — and this check is what keeps it true, because the
# duplicate is never written deliberately: it appears as one innocent-looking
# line inside whatever command needs a backend name.
#
# So the shape of that line is what is banned. Reading `models.default_backend`
# (or either role pointer) anywhere outside the resolver, the config engine, and
# the config-display command means a second chain has started. Since 27d the
# same holds for a suite's members: looking one up by role (`members.find(`,
# `members.at(`, `members[`) is the suite rung restated, and only the resolver,
# the config engine, the doctor and the suite verbs and their admin twins --
# which display, validate and write members, never run one -- may do it.
#
# This is the structural half of the item's acceptance criterion. The table test
# in tests/business/harness/roles_test.cpp proves the chain is CORRECT; this proves it is
# the ONLY one. Neither is sufficient alone: a correct resolver nobody calls
# fixes nothing.
#
# It refuses to run against an empty source list, so it cannot pass vacuously.

if(NOT DEFINED SOURCE_DIR)
    message(FATAL_ERROR "SOURCE_DIR must be set")
endif()

file(GLOB_RECURSE sources "${SOURCE_DIR}/*.cpp")
list(LENGTH sources source_count)
if(source_count EQUAL 0)
    message(FATAL_ERROR "one-role-resolver check found no sources under ${SOURCE_DIR}")
endif()

# Files entitled to touch the raw fields:
#   harness/roles.cpp    -- the resolver itself; this IS the one chain
#   contracts/config.cpp   -- parses them out of YAML
#   contracts/config_edit.cpp / config_template.cpp -- writes and documents them
#   harness/harness.cpp  -- holds default_model() for display; calls the resolver
#   cli/config_cmd.cpp -- `config get models.default` must print the raw value
#   cli/check.cpp   -- validates each pointer AS WRITTEN, which is the one
#                           place the unresolved value is the point
#   cli/config_suites.cpp, httpserver/admin_suites.cpp, operations/suites.cpp
#                        -- the suite verbs, their twins and the rules both
#                           share write, display and validate members (27d)
#   cli/provider_offer.cpp -- registration (28b) sets models.default only
#                           when it is EMPTY as written, never resolving it
#   operations/backend_fields.cpp -- the one add (M33) every door that writes
#                           an entry shares sets models.default by the same
#                           rule, EMPTY as written, never resolving it; the
#                           one delete clears each pointer that names, as
#                           written, the entry it removes
#   scope/scope.cpp -- an app's view (59f) rewrites each pointer AS WRITTEN
#                           so none names a backend outside the scope; the
#                           resolver then runs over the narrowed config
#   contracts/config_diff.cpp -- a reload's diff (62b) compares each pointer
#                           and suite member AS WRITTEN, the served file
#                           against the file on disk; it resolves nothing,
#                           and the rebuilt server resolves through the chain
set(allowed
    "business/harness/roles.cpp"
    "data/contracts/config.cpp"
    "data/contracts/config_edit.cpp"
    "data/contracts/config_template.cpp"
    "business/harness/harness.cpp"
    "presentation/cli/config_cmd.cpp"
    "presentation/cli/check.cpp"
    "presentation/cli/config_suites.cpp"
    "presentation/httpserver/admin_suites.cpp"
    "presentation/operations/suites.cpp"
    "presentation/cli/provider_offer.cpp"
    "presentation/operations/backend_fields.cpp"
    "business/scope/scope.cpp"
    "data/contracts/config_diff.cpp"
)

# Every allowance names a file that exists: one left behind by a move would
# allow nothing -- or, worse, allow a new file that took the old name (A1).
foreach(entry IN LISTS allowed)
    if(NOT EXISTS "${SOURCE_DIR}/${entry}")
        message(FATAL_ERROR "the allowlist names ${entry}, which is not under ${SOURCE_DIR} -- "
                            "a file that moved must move here too")
    endif()
endforeach()

set(offenders "")
set(scanned 0)
foreach(source IN LISTS sources)
    file(RELATIVE_PATH relative "${SOURCE_DIR}" "${source}")

    set(is_allowed FALSE)
    foreach(entry IN LISTS allowed)
        if(relative STREQUAL entry)
            set(is_allowed TRUE)
            break()
        endif()
    endforeach()
    if(is_allowed)
        continue()
    endif()

    math(EXPR scanned "${scanned} + 1")
    file(STRINGS "${source}" lines)
    set(line_number 0)
    foreach(line IN LISTS lines)
        math(EXPR line_number "${line_number} + 1")

        # Documentation must be able to name what the rule forbids.
        string(STRIP "${line}" stripped)
        if(stripped MATCHES "^(//|/\\*|\\*)")
            continue()
        endif()

        if(line MATCHES "models\\.default_backend" OR
           line MATCHES "models\\.default_embedding" OR
           line MATCHES "models\\.default_extraction" OR
           line MATCHES "members(\\.find\\(|\\.at\\(|\\[)")
            list(APPEND offenders "${relative}:${line_number}: ${stripped}")
        endif()
    endforeach()
endforeach()

if(scanned EQUAL 0)
    message(FATAL_ERROR "one-role-resolver check scanned no files -- the allowlist swallowed them")
endif()

if(offenders)
    string(REPLACE ";" "\n  " pretty "${offenders}")
    message(FATAL_ERROR
        "A second role-resolution chain is starting:\n  ${pretty}\n"
        "Reading models.default_* or a suite's member directly is how the CLI and the HTTP plane "
        "come to disagree. "
        "Call harness::resolve_backend_key() (or resolve_chat_backend()) instead -- it takes "
        "the override and any per-feature pin and applies the whole chain. If this file genuinely "
        "needs the raw value, add it to the allowlist in this file WITH a reason.")
endif()

message(STATUS
    "one-role-resolver check: ${scanned} files, no second resolution chain - OK")
