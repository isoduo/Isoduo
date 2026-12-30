cmake_minimum_required(VERSION 3.25)

execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${BUILD_DIR}"
  -C "${CONFIG}" -L "^primary_core$" --show-only=json-v1
  OUTPUT_VARIABLE inventory COMMAND_ERROR_IS_FATAL ANY)
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/component_case_inventory.tsv" crosswalk)
set(expected)
set(prefixes)
foreach(row IN LISTS crosswalk)
  if(row MATCHES "^#")
    continue()
  endif()
  if(NOT row MATCHES "^[^\t]+\t[^\t]+\t(([a-zA-Z0-9_]+)\.[a-zA-Z0-9_]+)\t(all|debug)$")
    message(FATAL_ERROR "Invalid component case mapping: ${row}")
  endif()
  set(name "${CMAKE_MATCH_1}")
  list(APPEND prefixes "${CMAKE_MATCH_2}")
  if(CMAKE_MATCH_3 STREQUAL "all" OR CONFIG MATCHES "^(Debug)?$")
    list(APPEND expected "${name}")
  endif()
endforeach()
# Cases added after the fixed legacy crosswalk.
list(APPEND expected
  application_calls.motionNotificationStopsAfterNestedFailure
  application_calls.nestedChangeNotification
  application_calls.replacingButtonActionSemantically
  application_calls.removingInvokedButton
  application_calls.removingInvokedButtonSemantically
  components.confirmationMembershipControlsTextEditing
  components.plainConfirmationTextEditingParity
  components.richConfirmationTextEditingParity
  field_connection.displayReadKeepsOriginalInstance
  field_connection.groupAcceptsSubmittedTextWhileNewerEditsSurvive
  field_connection.groupAcceptanceLeavesAReplacedMember_Checkbox
  field_connection.groupRejectionLeavesAReplacedMember_Checkbox
  field_connection.groupAcceptanceLeavesAReplacedMember_PlainText
  field_connection.groupRejectionLeavesAReplacedMember_PlainText
  field_connection.groupAcceptanceLeavesAReplacedMember_RichTextKind
  field_connection.groupRejectionLeavesAReplacedMember_RichTextKind
  field_connection.groupAcceptanceLeavesAReplacedMember_RadioGroup
  field_connection.groupRejectionLeavesAReplacedMember_RadioGroup
  field_connection.groupAcceptanceLeavesAReplacedMember_Slider
  field_connection.groupRejectionLeavesAReplacedMember_Slider
  field_connection.groupAcceptanceLeavesAReplacedMember_Dropdown
  field_connection.groupRejectionLeavesAReplacedMember_Dropdown
  field_connection.groupAcceptsAMemberWhoseReplacementFailed
  field_connection.groupAcceptanceKeepsTheErrorOfAReplacedSource
  field_connection.groupLeavesAReplacedMemberAsASingleConfirmDoes_RadioGroup
  field_connection.groupLeavesAReplacedMemberAsASingleConfirmDoes_Dropdown
  field_connection.groupLeavesAReplacedMemberAsASingleConfirmDoes_RichTextKind
  field_connection.notificationRequiresCurrentInstallation_ShownProgress
  field_connection.notificationDisplacedDuringSemanticCapture
  field_connection.writerCompletesAcrossSourceReplacement
  field_connection.cancellationRemovingTheFieldSkipsRefresh
  field_connection.stoppedFieldConnectionEndsAtTeardown
  field_connection.fieldNotificationRequiresCurrentInstallation_Checkbox
  field_connection.fieldNotificationRequiresCurrentInstallation_PlainText
  field_connection.fieldNotificationRequiresCurrentInstallation_RichTextKind
  field_connection.fieldNotificationRequiresCurrentInstallation_RadioGroup
  field_connection.fieldNotificationRequiresCurrentInstallation_Slider
  field_connection.fieldNotificationRequiresCurrentInstallation_Dropdown
  field_connection.fieldNotificationRequiresCurrentInstallation_List
  field_connection.listWriterReplacingItsSource
  field_connection.semanticListSelectionKeepsNestedCandidate
  handles.componentStoreKeepsSurvivorAddresses
  removals.focusTargetDisabledByTheCompositionWriteBack
  removals.addingPageMemberRechecksTheOriginal
  removals.confirmedCheckboxRefusalAfterRemoval
  removals.mixedConfirmationKeepsOriginalBatch
  removals.listSelectionRechecksAdmissionAfterReading
  removals.completedListSelectionDoesNotRepaintPendingList
  removals.menuRowWriteRemovesItsList
  removals.blurDisablingTheDropdownPreventsOpening
  removals.popupChoiceCompletesWhenItsWriterRemovesTheDropdown
  removals.semanticDescriptionKeepsLiveLabels
  removals.retiredDescriptionSkipsLaterReaders
  removals.semanticDeliveryKeepsHistoricalInstances
  removals.semanticCaptureKeepsUnvisitedIdentity
  removals.semanticHoverRechecksModalAdmission
  sem01.typedInvokeAcrossCapture
  sem01.semanticInvokeAcrossCapture
  sem01.descriptionCannotRetargetDuringCapture
  sem01.hoverCannotRetargetDuringCapture
  sem01.menuCannotRetargetDuringCapture)
list(REMOVE_DUPLICATES prefixes)
list(JOIN prefixes "|" prefix_pattern)
string(JSON count LENGTH "${inventory}" tests)
set(actual)
if(count GREATER 0)
  math(EXPR last "${count} - 1")
  foreach(index RANGE ${last})
    string(JSON name GET "${inventory}" tests ${index} name)
    if(name MATCHES "^(${prefix_pattern})\\." OR name IN_LIST prefixes)
      list(APPEND actual "${name}")
    endif()
  endforeach()
endif()
list(SORT expected)
list(SORT actual)
if(NOT actual STREQUAL expected)
  set(missing ${expected})
  set(unmapped ${actual})
  list(REMOVE_ITEM missing ${actual})
  list(REMOVE_ITEM unmapped ${expected})
  message(FATAL_ERROR "Component case inventory differs. Missing: ${missing}. Unmapped: ${unmapped}. Check duplicate registrations if both lists are empty.")
endif()
