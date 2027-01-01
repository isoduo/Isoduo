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
require(linux "      - name: Check desktop inventories and the allocation failure case\n${built}        run: >-\n          cmake ")
require(linux "        id: display_independent\n${built}        run: cmake \"-DPRESET=linux-\${{ matrix.compiler }}-release\" \"-DREPORT_DIR=\${{ runner.temp }}/desktop-reports/display-independent\" -P cmake/ci/TestLinuxDisplayIndependent.cmake\n")

# DG03 runs where Debug and Release are already built. It stays advisory, so
# the required CTest selection must leave it out.
file(READ "${workflows}/render.yml" render)
string(REGEX MATCHALL "-DISODUO_TEST_WINDOWS_DIAGNOSTIC_OUTPUT=ON" enabled "${render}")
list(LENGTH enabled count)
if(NOT count EQUAL 2)
  message(SEND_ERROR "render.yml must enable the diagnostic output trial in Debug and Release")
endif()
require(render "\"-DEXCLUDE=$env:NATIVE_TESTS|^vulkan_no_driver$|^windows_diagnostic_\"\n")
set(diagnostic_presets release debug)
set(diagnostic_configurations Release Debug)
# Both captures are registered per configuration, so CTest needs -C.
foreach(config configuration IN ZIP_LISTS diagnostic_presets diagnostic_configurations)
  require(render "        continue-on-error: true\n        run: >-\n          ctest --preset windows-clang-cl-${config} -C ${configuration} --timeout 900 --no-tests=error -V -R '^windows_diagnostic_'\n          --output-junit windows-diagnostic-trial.xml\n")
  require(render "name: windows-diagnostic-trial-windows-clang-cl-${config}-\${{ github.sha }}-\${{ github.run_id }}-\${{ github.run_attempt }}\n")
endforeach()
require(render "windows-clang-cl-release \${{ steps.diagnostic_trial.outcome }} windows_diagnostic_trial\n")
require(render "windows-clang-cl-debug \${{ steps.diagnostic_build.outcome != 'success' && steps.diagnostic_build.outcome || steps.diagnostic_trial.outcome }} windows_diagnostic_trial\n")
