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
