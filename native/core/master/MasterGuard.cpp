#include "master/MasterGuard.h"

#include <exception>

#ifdef _WIN32
#include <windows.h>
#endif

namespace craft {

namespace {

struct GuardContext {
  const std::function<void()>* work = nullptr;
  std::exception_ptr error;
};

void callWork(void* p) {
  GuardContext* c = static_cast<GuardContext*>(p);
  try {
    (*c->work)();
  } catch (...) {
    c->error = std::current_exception();
  }
}

#ifdef _WIN32
// No C++ object with a destructor may live in a function that uses __try, hence this small function of its own.
unsigned long guardedCall(void (*fn)(void*), void* context) {
  __try {
    fn(context);
    return 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return GetExceptionCode();
  }
}
#else
unsigned long guardedCall(void (*fn)(void*), void* context) {
  fn(context);
  return 0;
}
#endif

}  // namespace

bool runGuarded(const std::function<void()>& work, unsigned long* faultCode) {
  GuardContext context;
  context.work = &work;
  const unsigned long code = guardedCall(&callWork, &context);
  if (faultCode) *faultCode = code;
  if (code != 0) return false;
  if (context.error) std::rethrow_exception(context.error);
  return true;
}

}  // namespace craft
