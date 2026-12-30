cmake_minimum_required(VERSION 3.25)
set(project "${CMAKE_CURRENT_LIST_DIR}/..")

function(read out path)
  file(READ "${project}/${path}" text)
  string(REPLACE "\r" "" text "${text}")
  set("${out}" "${text}" PARENT_SCOPE)
endfunction()

# The text of one job, from its key up to the next job.
function(job out text name)
  string(FIND "${text}" "\n  ${name}:\n" start)
  if(start EQUAL -1)
    message(SEND_ERROR "Missing job ${name}")
    set("${out}" "" PARENT_SCOPE)
    return()
  endif()
  math(EXPR start "${start} + 1")
  string(SUBSTRING "${text}" ${start} -1 rest)
  string(REGEX MATCH "\n  [A-Za-z0-9_-]+:\n" next "${rest}")
  if(next)
    string(FIND "${rest}" "${next}" end)
    string(SUBSTRING "${rest}" 0 ${end} rest)
  endif()
  set("${out}" "${rest}\n" PARENT_SCOPE)
endfunction()

function(expect name variable)
  foreach(wanted IN LISTS ARGN)
    string(FIND "${${variable}}" "${wanted}" found)
    if(found EQUAL -1)
      message(SEND_ERROR "${name}: expected '${wanted}' in:\n${${variable}}")
    endif()
  endforeach()
endfunction()

read(release .github/workflows/release.yml)
string(REGEX REPLACE "\n *#[^\n]*" "" release "${release}")

# Manual dispatch is the only trigger, so no PR, push, tag or schedule starts a suite.
if(NOT release MATCHES "\non:\n  workflow_dispatch:\n\npermissions:\n")
  message(SEND_ERROR "Release must be started by workflow_dispatch only")
endif()
job(decide "${release}" decide)
expect(decide decide "stress: \${{ steps.decide.outputs.stress }}" "id: decide")

set(names clipboard-stress uia-stress)
set(scripts RunClipboardCandidate RunUiaCandidate)
set(checks clipboard_stress uia-stress)
foreach(name script check IN ZIP_LISTS names scripts checks)
  job(stress "${release}" ${name})
  expect(${name} stress
    "\n    needs: decide\n"
    "\n    if: github.event_name == 'workflow_dispatch' && github.ref == 'refs/heads/main'\n"
    "\n    continue-on-error: \${{ needs.decide.outputs.stress != 'promoted' }}\n"
    "\n    runs-on: windows-latest\n" "ref: \${{ github.sha }}"
    "RELEASE_DECISION: \${{ needs.decide.result }}" "RUNNER_ENVIRONMENT: \${{ runner.environment }}"
    "run: cmake -P cmake/ci/${script}.cmake"
    "name: release-stress-\${{ github.run_attempt }}-"
    "windows-clang-cl-release \${{ steps.stress.outcome }} ${check}")
endforeach()

# The UIA job publishes its derived table and receipt, never the evidence. The
# suite's step times out before the job does, so the uploads still run.
job(uia "${release}" uia-stress)
expect(uia-stress uia "\n        timeout-minutes: 105\n"
  "        if: always()\n        uses: actions/upload-artifact@v4\n        with:\n          name: release-evidence-\${{ github.run_attempt }}-uia\n          path: \${{ runner.temp }}/uia-\${{ github.run_id }}-\${{ github.run_attempt }}/outcomes.tsv\n")
string(REGEX MATCHALL "\n          path: [^\n]*" uploads "${uia}")
if(NOT uploads MATCHES "^\n          path: [^;]*/receipt/;\n          path: [^;]*/outcomes[.]tsv$")
  message(SEND_ERROR "UIA uploads more than its receipt and table: ${uploads}")
endif()

# Unpromoted trials cannot delay the draft: its job does not wait for them.
job(draft "${release}" draft)
expect(draft draft "\n    needs: [decide, archives]\n" "needs.decide.outputs.stress == 'unpromoted'"
  "github.event_name == 'workflow_dispatch'" "steps: &draft")
if(draft MATCHES "always\\(\\)|cancelled\\(\\)|-stress\\]")
  message(SEND_ERROR "The unpromoted draft must still require decide and archives: ${draft}")
endif()
# Once promoted it waits for both, and runs after their failure to report it.
job(promoted "${release}" draft-promoted)
expect(draft-promoted promoted "\n    needs: [decide, archives, clipboard-stress, uia-stress]\n"
  "!cancelled() && github.event_name == 'workflow_dispatch' && needs.decide.result == 'success' &&"
  "needs.archives.result == 'success' && needs.decide.outputs.stress == 'promoted'"
  "steps: *draft")

# Receipts, gate, eligibility recheck and creation, with nothing between the
# last two and no step that survives an earlier failure.
string(REGEX MATCHALL "\n      - (name|uses): [^\n]*" steps "${draft}")
string(REPLACE "\n      - " "" steps "${steps}")
if(NOT steps STREQUAL "uses: actions/checkout@v4;name: Download this attempt's stress receipts;name: Apply the release gate;name: Check the release again;name: Create the draft release")
  message(SEND_ERROR "Unexpected draft steps: ${steps}")
endif()
expect(draft draft "RELEASE_NEEDS: \${{ toJSON(needs) }}" "-P cmake/ci/GateRelease.cmake"
  "pattern: release-stress-\${{ github.run_attempt }}-*")
if(draft MATCHES "continue-on-error|\n        if: [^\n]*(always|failure|cancelled)\\(")
  message(SEND_ERROR "A draft step ignores failures: ${draft}")
endif()

# Either archive failing fails the reusable job the draft requires.
read(archives .github/workflows/archives.yml)
foreach(name IN ITEMS windows ubuntu)
  job(archive "${archives}" ${name})
  if(archive MATCHES "\n    (if|continue-on-error):")
    message(SEND_ERROR "Archive job ${name} can be skipped or excused")
  endif()
endforeach()

# No other workflow, action, preset or CTest registration starts a suite.
file(GLOB_RECURSE automation RELATIVE "${project}" "${project}/.github/*.yml")
list(APPEND automation CMakeLists.txt CMakePresets.json cmake/LinuxPresets.json
  cmake/LinuxDesktop.cmake tests/register_verification.cmake)
foreach(path IN LISTS automation)
  read(text "${path}")
  if(NOT path STREQUAL ".github/workflows/release.yml" AND
     text MATCHES "Run(ClipboardCandidate|UiaCandidate|UiaStress)")
    message(SEND_ERROR "${path} can start candidate stress work")
  endif()
endforeach()
