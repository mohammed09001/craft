#pragma once

// Runs a piece of geometry-kernel work so that a hardware fault inside the kernel (an access violation, a stack overflow) comes back as a result instead of
// ending the process. The Manifold kernel has crashed on degenerate booleans built from this planner's own prisms (see MASTER_MOLD_REPAIR_REPORT.md); the
// planner turns such a fault into a failed candidate and moves on. A fault may leave the kernel's data for that call in an unknown state, so the objects it was
// building are dropped, never used. Exceptions thrown by `work` are rethrown to the caller as usual.

#include <functional>

namespace craft {

/// True when `work` returned normally; false when it faulted (then `faultCode` is the platform's exception code; 0 on platforms without the guard).
bool runGuarded(const std::function<void()>& work, unsigned long* faultCode);

}  // namespace craft
