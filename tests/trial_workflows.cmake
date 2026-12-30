cmake_minimum_required(VERSION 3.25)
set(workflows "${CMAKE_CURRENT_LIST_DIR}/../.github/workflows")

function(require workflow text)
  file(READ "${workflows}/${workflow}.yml" yaml)
  string(FIND "${yaml}" "${text}" found)
  if(found EQUAL -1)
    message(SEND_ERROR "${workflow}.yml is missing:\n${text}")
  endif()
endfunction()

# Trials promoted by revision must see main and tag pushes, and a rerun
# must not overwrite or lose an earlier attempt's evidence.
require(pointer-trial "  push:\n    branches: [main]\n    tags: ['**']\n")
require(pointer-trial
  "name: pointer-trial-\${{ github.sha }}-\${{ github.run_id }}-\${{ github.run_attempt }}-windows-clang-cl-release\n")

# ADR 0021: one command per run step. A failed inventory check must not hide
# the display-independent results.
file(READ "${workflows}/linux.yml" linux)
string(FIND "${linux}" "run: |" block)
if(NOT block EQUAL -1)
  message(SEND_ERROR "linux.yml has a multi-command run block")
endif()
set(built "        if: \${{ !cancelled() && steps.desktop_build.outcome == 'success' }}\n")
require(linux "      - name: Check desktop inventories and the allocation failure case\n${built}        run: >-\n          ctest ")
require(linux "        id: display_independent\n${built}        run: cmake \"-DPRESET=linux-\${{ matrix.compiler }}-release\" -P cmake/ci/TestLinuxDisplayIndependent.cmake\n")
