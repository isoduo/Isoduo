# Native adapters keep their own pacing state. A frame time they hold has no way into the UI environment: applying
# a sample, advancing the clock and dispatching callbacks are private to HostInput, which gives them to HostSession
# alone. Each probe stands in for an adapter's class, so that friendship given back to one fails here.
function(check_frame_ownership name adapter body forbidden)
  set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
  set(source "#include \"core_internal.hpp\"
#include \"host_input.hpp\"
#include <chrono>
#include <optional>
namespace ${adapter} {
  std::optional<std::chrono::steady_clock::time_point> pendingPaintTime_;
  bool awaitingPaint_ = false;
  void probe([[maybe_unused]] isoduo::detail::UiState& state) {
    ${body}
  }
};
}
")
  try_compile(compiled
    SOURCE_FROM_CONTENT "${name}.cpp" "${source}"
    CMAKE_FLAGS "-DINCLUDE_DIRECTORIES=${PROJECT_SOURCE_DIR}/src;${PROJECT_SOURCE_DIR}/include;${PROJECT_BINARY_DIR}/generated/include"
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    NO_CACHE OUTPUT_VARIABLE output)
  if(forbidden)
    if(compiled OR NOT output MATCHES "${forbidden}[^\n]*private")
      message(FATAL_ERROR "${name}: expected the compiler to refuse the private ${forbidden}\n${output}")
    endif()
  elseif(NOT compiled)
    message(FATAL_ERROR "${name}: legitimate native pacing failed to compile\n${output}")
  endif()
endfunction()

set(windows_adapter "isoduo::detail { class DesktopHost")
set(desktop_adapter "isoduo { class Desktop")
foreach(adapter IN ITEMS windows desktop)
  check_frame_ownership(${adapter}_pacing "${${adapter}_adapter}" [=[
    pendingPaintTime_ = std::chrono::steady_clock::now();
    awaitingPaint_ = state.animationRunning() || state.hasFrameRequests();
    if (state.scheduleFrames) state.scheduleFrames();]=] "")
  check_frame_ownership(${adapter}_sample "${${adapter}_adapter}"
    "const isoduo::detail::UiState::HostFrame sample(state, pendingPaintTime_);" HostFrame)
  check_frame_ownership(${adapter}_advance "${${adapter}_adapter}"
    "state.advanceFrameTime({});" advanceFrameTime)
  check_frame_ownership(${adapter}_dispatch "${${adapter}_adapter}"
    "state.dispatchFrames();" dispatchFrames)
  check_frame_ownership(${adapter}_stored_time "${${adapter}_adapter}"
    "state.frameTime_ = *pendingPaintTime_;" frameTime_)
  check_frame_ownership(${adapter}_panel "${${adapter}_adapter}"
    "isoduo::detail::HostInput(state).withFrameTime(pendingPaintTime_, {});" withFrameTime)
endforeach()
