# libScePad

## change [scePadSetVibrationForce]

- [scePadSetVibrationForce](../../../core/libs/prx/libScePad/Export.cpp) (libScePad) - validates initialization, non-null parameter, and known handle (`SpecialHandle` returns `PAD_OK`, standard handles copy the parameter via `GuestCopyIn_nid_no_patch` and update port vibration). In this model the force flag has no separate system-setting override because no system vibration-off policy is modelled.

## change [scePadSetAngularVelocityBiasCorrectionState]

- [scePadSetAngularVelocityBiasCorrectionState](../../../core/libs/prx/libScePad/Export.cpp) (libScePad) - inferred signature `(int handle, bool enabled)` follows `scePadSetTiltCorrectionState` and `scePadSetAngularVelocityDeadbandState`. Per-port bias correction estimates stationary zero-rate gyroscope drift (`|axis| < 0.05 rad/s`) and subtracts it before deadband and orientation fusion, resetting on disable or `scePadResetOrientation`; console threshold and convergence constants are unmeasured.

## change [scePadIsCoPilot, scePadIsMoveReproductionModel]

- [scePadIsCoPilot, scePadIsMoveReproductionModel](../../../core/libs/prx/libScePad/Export.cpp) (libScePad) - both require initialization (`0x80920005` before `scePadInit`). `scePadIsCoPilot` returns per-port co-pilot state updated by `scePadSetIsCoPilot` (default 0, and 0 for non-port handles); `scePadIsMoveReproductionModel` returns 0 because no Move controller is modelled. Console driver ioctl responses are unmeasured.

## add Unknown function info

- [scePadSetForceIntercepted](../../../core/libs/prx/libScePad/Export.cpp) (libScePad) - returns `PAD_ERROR_NOT_INITIALIZED` before `scePadInit`, otherwise toggles global interception in `PadState`, reporting `0x80000000` (`SCE_PAD_BUTTON_INTERCEPTED`) and suppressing normal/injected inputs in `scePadRead` and `scePadReadState`. Exact console privilege and pre-init error codes are unmeasured.
- [scePadResetOrientationForTracker](../../../core/libs/prx/libScePad/Export.cpp) (libScePad) - delegates to `scePadResetOrientation`, resetting the port's orientation quaternion and gyro bias estimate; tracker-specific calibration state is not modelled and console behavior is unmeasured.
- [scePadSetIsCoPilot](../../../core/libs/prx/libScePad/Export.cpp) (libScePad) - validates initialization and known handle, storing per-port co-pilot state queried by `scePadIsCoPilot` (special handles return `PAD_OK` without effect). Actual dual-controller co-pilot input merging is not modelled and console error codes are unmeasured.
