// Protocol Buffers - Google's data interchange format
// Copyright 2026 Google LLC.  All rights reserved.
//
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file or at
// https://developers.google.com/open-source/licenses/bsd

#include "python/free_threading/access_guard.h"

// clang-format off
#include "Python.h"
// clang-format on

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>  // NOLINT
#include <vector>

#include <gtest/gtest.h>

// Must be last.
#include "upb/port/def.inc"

namespace {

// Initializes the embedded Python runtime once and detaches the main thread so
// that `ScopedPyThreadState` properly attaches/detaches on every thread (and
// never holds the GIL or blocks CPython 3.14 stop-the-world pauses while
// joining worker threads).
void EnsurePythonInitialized() {
  static const bool initialized = [] {
    if (!Py_IsInitialized()) {
      Py_Initialize();
      (void)PyEval_SaveThread();
    }
    return true;
  }();
  (void)initialized;
}

// Ensures the Python runtime is initialized and the current thread holds an
// attached PyThreadState so PyErr_* calls work in C++ unit tests. Does NOT
// alter the TSan AccessGuard enable flag so tests can verify default behavior.
class ScopedPyThreadState {
 public:
  ScopedPyThreadState() {
    EnsurePythonInitialized();
    gil_state_ = PyGILState_Ensure();
  }

  ~ScopedPyThreadState() {
    PyErr_Clear();
    PyGILState_Release(gil_state_);
  }

  ScopedPyThreadState(const ScopedPyThreadState&) = delete;
  ScopedPyThreadState& operator=(const ScopedPyThreadState&) = delete;

 private:
  PyGILState_STATE gil_state_;
};

// Enables PyUpb_AccessGuard for the duration of a test under TSan builds and
// restores the default disabled state on exit. No-op outside TSan builds.
class ScopedEnableAccessGuardInTsan {
 public:
  ScopedEnableAccessGuardInTsan() {
#if defined(Py_GIL_DISABLED) && UPB_TSAN
    PyUpb_AccessGuard_SetEnabledInTsanForTesting(true);
#endif
  }

  ~ScopedEnableAccessGuardInTsan() {
#if defined(Py_GIL_DISABLED) && UPB_TSAN
    PyUpb_AccessGuard_SetEnabledInTsanForTesting(false);
#endif
  }

  ScopedEnableAccessGuardInTsan(const ScopedEnableAccessGuardInTsan&) = delete;
  ScopedEnableAccessGuardInTsan& operator=(
      const ScopedEnableAccessGuardInTsan&) = delete;
};

#ifdef Py_GIL_DISABLED
void ExpectConcurrentAccessError() {
  ASSERT_NE(PyErr_Occurred(), nullptr);
  EXPECT_TRUE(PyErr_ExceptionMatches(PyExc_RuntimeError));
  PyObject* type = nullptr;
  PyObject* value = nullptr;
  PyObject* traceback = nullptr;
  PyErr_Fetch(&type, &value, &traceback);
  ASSERT_NE(value, nullptr);
  PyObject* str = PyObject_Str(value);
  ASSERT_NE(str, nullptr);
  const char* msg = PyUnicode_AsUTF8(str);
  ASSERT_NE(msg, nullptr);
  EXPECT_NE(std::string(msg).find("Concurrent message access detected"),
            std::string::npos)
      << "Unexpected RuntimeError message: " << msg;
  Py_DECREF(str);
  Py_XDECREF(type);
  Py_XDECREF(value);
  Py_XDECREF(traceback);
}
#endif  // Py_GIL_DISABLED

TEST(PyUpbAccessGuardTest, DefaultBehaviorAndTsanToggle) {
  ScopedPyThreadState py_thread;
  PyUpb_AccessGuard guard;
  PyUpb_AccessGuard_Init(&guard);

#if defined(Py_GIL_DISABLED) && !UPB_TSAN
  // In non-TSan free-threaded builds, AccessGuard must be enabled by default
  // without calling SetEnabledInTsanForTesting(true).
  EXPECT_FALSE(PyUpb_AccessGuard_DebugIsWriteLocked(&guard));
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(&guard));
  EXPECT_TRUE(PyUpb_AccessGuard_DebugIsWriteLocked(&guard));
  EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireRead(&guard));
  ExpectConcurrentAccessError();
  EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireWrite(&guard));
  ExpectConcurrentAccessError();
  PyUpb_AccessGuard_ReleaseWrite(&guard);
  EXPECT_FALSE(PyUpb_AccessGuard_DebugIsWriteLocked(&guard));

  // SetEnabledInTsanForTesting(false) must be a no-op outside TSan builds.
  PyUpb_AccessGuard_SetEnabledInTsanForTesting(false);
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(&guard));
  EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireRead(&guard));
  ExpectConcurrentAccessError();
  PyUpb_AccessGuard_ReleaseWrite(&guard);
#elif defined(Py_GIL_DISABLED) && UPB_TSAN
  // Under TSan, AccessGuard defaults to disabled so its atomics do not create
  // artificial happens-before edges in normal user code.
  EXPECT_TRUE(PyUpb_AccessGuard_DebugIsWriteLocked(&guard));
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(&guard));
  EXPECT_TRUE(PyUpb_AccessGuard_TryAcquireRead(&guard));
  EXPECT_EQ(PyErr_Occurred(), nullptr);
  PyUpb_AccessGuard_ReleaseRead(&guard);
  PyUpb_AccessGuard_ReleaseWrite(&guard);

  // Enabling for testing activates contention checks.
  {
    ScopedEnableAccessGuardInTsan enable;
    EXPECT_FALSE(PyUpb_AccessGuard_DebugIsWriteLocked(&guard));
    ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(&guard));
    EXPECT_TRUE(PyUpb_AccessGuard_DebugIsWriteLocked(&guard));
    EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireRead(&guard));
    ExpectConcurrentAccessError();
    PyUpb_AccessGuard_ReleaseWrite(&guard);
  }

  // Disabled again after scope exit.
  EXPECT_TRUE(PyUpb_AccessGuard_DebugIsWriteLocked(&guard));
#else
  // Under standard GIL builds, all operations are no-ops that succeed.
  EXPECT_TRUE(PyUpb_AccessGuard_DebugIsWriteLocked(&guard));
  EXPECT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(&guard));
  EXPECT_TRUE(PyUpb_AccessGuard_TryAcquireRead(&guard));
  EXPECT_EQ(PyErr_Occurred(), nullptr);
  PyUpb_AccessGuard_ReleaseRead(&guard);
  PyUpb_AccessGuard_ReleaseWrite(&guard);
#endif
}

TEST(PyUpbAccessGuardTest, ReadWriteLifecycleAndContention) {
  ScopedPyThreadState py_thread;
  ScopedEnableAccessGuardInTsan enable;
  PyUpb_AccessGuard guard;
  PyUpb_AccessGuard_Init(&guard);

  // Multiple shared readers may hold the guard simultaneously.
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireRead(&guard));
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireRead(&guard));
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireRead(&guard));
#ifdef Py_GIL_DISABLED
  EXPECT_FALSE(PyUpb_AccessGuard_DebugIsWriteLocked(&guard));
  EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireWrite(&guard));
  ExpectConcurrentAccessError();
#endif
  PyUpb_AccessGuard_ReleaseRead(&guard);
  PyUpb_AccessGuard_ReleaseRead(&guard);
#ifdef Py_GIL_DISABLED
  // Still one reader held.
  EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireWrite(&guard));
  ExpectConcurrentAccessError();
#endif
  PyUpb_AccessGuard_ReleaseRead(&guard);

  // With all readers released, write acquisition succeeds and excludes both
  // readers and writers.
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(&guard));
  EXPECT_TRUE(PyUpb_AccessGuard_DebugIsWriteLocked(&guard));
#ifdef Py_GIL_DISABLED
  EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireRead(&guard));
  ExpectConcurrentAccessError();
  EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireWrite(&guard));
  ExpectConcurrentAccessError();
#endif
  PyUpb_AccessGuard_ReleaseWrite(&guard);
#ifdef Py_GIL_DISABLED
  EXPECT_FALSE(PyUpb_AccessGuard_DebugIsWriteLocked(&guard));
#endif

  // Guard is cleanly lockable again.
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireRead(&guard));
  PyUpb_AccessGuard_ReleaseRead(&guard);
}

TEST(PyUpbAccessGuardTest, InitBornWriteLockedAndReleaseWrite) {
  ScopedPyThreadState py_thread;
  ScopedEnableAccessGuardInTsan enable;
  PyUpb_AccessGuard parent;
  PyUpb_AccessGuard_Init(&parent);

  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(&parent));
  PyUpb_WriteAccess split_from = {&parent};

  PyUpb_AccessGuard child;
  PyUpb_AccessGuard_InitBornWriteLocked(&child, split_from);
  EXPECT_TRUE(PyUpb_AccessGuard_DebugIsWriteLocked(&child));
#ifdef Py_GIL_DISABLED
  EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireRead(&child));
  ExpectConcurrentAccessError();
  EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireWrite(&child));
  ExpectConcurrentAccessError();
#endif

  PyUpb_AccessGuard_ReleaseWrite(&child);
#ifdef Py_GIL_DISABLED
  EXPECT_FALSE(PyUpb_AccessGuard_DebugIsWriteLocked(&child));
#endif
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(&child));
  PyUpb_AccessGuard_ReleaseWrite(&child);

  PyUpb_AccessGuard_ReleaseWrite(&parent);
}

TEST(PyUpbAccessGuardTest, DowngradeWriteToRead) {
  ScopedPyThreadState py_thread;
  ScopedEnableAccessGuardInTsan enable;

  // 1. Downgrade from TryAcquireWrite.
  PyUpb_AccessGuard guard;
  PyUpb_AccessGuard_Init(&guard);
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(&guard));
  EXPECT_TRUE(PyUpb_AccessGuard_DebugIsWriteLocked(&guard));

  PyUpb_AccessGuard_DowngradeWriteToRead(&guard);
#ifdef Py_GIL_DISABLED
  EXPECT_FALSE(PyUpb_AccessGuard_DebugIsWriteLocked(&guard));
  // Writers remain excluded, while another shared reader can now join.
  EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireWrite(&guard));
  ExpectConcurrentAccessError();
#endif
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireRead(&guard));
  PyUpb_AccessGuard_ReleaseRead(&guard);
#ifdef Py_GIL_DISABLED
  // Downgraded read lock is still held.
  EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireWrite(&guard));
  ExpectConcurrentAccessError();
#endif
  PyUpb_AccessGuard_ReleaseRead(&guard);
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(&guard));
  PyUpb_AccessGuard_ReleaseWrite(&guard);

  // 2. Downgrade from InitBornWriteLocked (split-guard WriteRead follower).
  PyUpb_AccessGuard parent;
  PyUpb_AccessGuard_Init(&parent);
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(&parent));
  PyUpb_WriteAccess split_from = {&parent};

  PyUpb_AccessGuard split;
  PyUpb_AccessGuard_InitBornWriteLocked(&split, split_from);
  PyUpb_AccessGuard_DowngradeWriteToRead(&split);
#ifdef Py_GIL_DISABLED
  EXPECT_FALSE(PyUpb_AccessGuard_DebugIsWriteLocked(&split));
  EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireWrite(&split));
  ExpectConcurrentAccessError();
#endif
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireRead(&split));
  PyUpb_AccessGuard_ReleaseRead(&split);
  PyUpb_AccessGuard_ReleaseRead(&split);
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(&split));
  PyUpb_AccessGuard_ReleaseWrite(&split);
  PyUpb_AccessGuard_ReleaseWrite(&parent);
}

void VerifyWriteReadDistinctPair(PyUpb_AccessGuard* dst,
                                 PyUpb_AccessGuard* src) {
  // Uncontended acquisition: write lock on dst, shared read lock on src.
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWriteReadDistinct(dst, src));
  EXPECT_TRUE(PyUpb_AccessGuard_DebugIsWriteLocked(dst));
#ifdef Py_GIL_DISABLED
  EXPECT_FALSE(PyUpb_AccessGuard_DebugIsWriteLocked(src));
  EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireRead(dst));
  ExpectConcurrentAccessError();
  EXPECT_TRUE(PyUpb_AccessGuard_TryAcquireRead(src));
  PyUpb_AccessGuard_ReleaseRead(src);
  EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireWrite(src));
  ExpectConcurrentAccessError();
#endif
  PyUpb_AccessGuard_ReleaseWrite(dst);
  PyUpb_AccessGuard_ReleaseRead(src);

#ifdef Py_GIL_DISABLED
  // Contention on dst (read-locked): fails and leaves src unlocked (rolls back
  // src if src < dst).
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireRead(dst));
  EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireWriteReadDistinct(dst, src));
  ExpectConcurrentAccessError();
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(src));
  PyUpb_AccessGuard_ReleaseWrite(src);
  PyUpb_AccessGuard_ReleaseRead(dst);

  // Contention on dst (write-locked): fails and leaves src unlocked.
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(dst));
  EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireWriteReadDistinct(dst, src));
  ExpectConcurrentAccessError();
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(src));
  PyUpb_AccessGuard_ReleaseWrite(src);
  PyUpb_AccessGuard_ReleaseWrite(dst);

  // Contention on src (write-locked): fails and leaves dst unlocked (rolls back
  // dst if dst < src).
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(src));
  EXPECT_FALSE(PyUpb_AccessGuard_TryAcquireWriteReadDistinct(dst, src));
  ExpectConcurrentAccessError();
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(dst));
  PyUpb_AccessGuard_ReleaseWrite(dst);
  PyUpb_AccessGuard_ReleaseWrite(src);

  // Read lock on src does NOT block WriteReadDistinct (src only needs read).
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireRead(src));
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWriteReadDistinct(dst, src));
  PyUpb_AccessGuard_ReleaseWrite(dst);
  PyUpb_AccessGuard_ReleaseRead(src);
  PyUpb_AccessGuard_ReleaseRead(src);
#endif
}

TEST(PyUpbAccessGuardTest, TryAcquireWriteReadDistinctBothOrderings) {
  ScopedPyThreadState py_thread;
  ScopedEnableAccessGuardInTsan enable;

  PyUpb_AccessGuard guards[2];
  PyUpb_AccessGuard_Init(&guards[0]);
  PyUpb_AccessGuard_Init(&guards[1]);
  ASSERT_LT(reinterpret_cast<uintptr_t>(&guards[0]),
            reinterpret_cast<uintptr_t>(&guards[1]));

  // dst < src branch.
  VerifyWriteReadDistinctPair(&guards[0], &guards[1]);
  // dst > src branch.
  VerifyWriteReadDistinctPair(&guards[1], &guards[0]);
}

#ifdef Py_GIL_DISABLED
TEST(PyUpbAccessGuardTest, MultithreadedStress) {
  EnsurePythonInitialized();
  ScopedEnableAccessGuardInTsan enable;

  PyUpb_AccessGuard guard;
  PyUpb_AccessGuard_Init(&guard);
  int shared_data = 0;

  constexpr int kNumWriters = 4;
  constexpr int kNumReaders = 8;
  constexpr int kIterations = 1000;

  std::atomic<int> active_writers{0};
  std::atomic<int> active_readers{0};
  std::vector<std::thread> threads;
  threads.reserve(kNumWriters + kNumReaders);

  for (int i = 0; i < kNumWriters; ++i) {
    threads.emplace_back([&, i] {
      ScopedPyThreadState thread_state;
      for (int step = 0; step < kIterations; ++step) {
        if (PyUpb_AccessGuard_TryAcquireWrite(&guard)) {
          active_writers.fetch_add(1, std::memory_order_relaxed);
          EXPECT_EQ(active_readers.load(std::memory_order_relaxed), 0);
          EXPECT_EQ(active_writers.load(std::memory_order_relaxed), 1);
          shared_data = i * kIterations + step;
          active_writers.fetch_sub(1, std::memory_order_relaxed);
          if ((step & 3) == 0) {
            PyUpb_AccessGuard_DowngradeWriteToRead(&guard);
            active_readers.fetch_add(1, std::memory_order_relaxed);
            EXPECT_EQ(active_writers.load(std::memory_order_relaxed), 0);
            (void)shared_data;
            active_readers.fetch_sub(1, std::memory_order_relaxed);
            PyUpb_AccessGuard_ReleaseRead(&guard);
          } else {
            PyUpb_AccessGuard_ReleaseWrite(&guard);
          }
        } else {
          ExpectConcurrentAccessError();
        }
      }
    });
  }

  for (int i = 0; i < kNumReaders; ++i) {
    threads.emplace_back([&] {
      ScopedPyThreadState thread_state;
      for (int step = 0; step < kIterations; ++step) {
        if (PyUpb_AccessGuard_TryAcquireRead(&guard)) {
          active_readers.fetch_add(1, std::memory_order_relaxed);
          EXPECT_EQ(active_writers.load(std::memory_order_relaxed), 0);
          (void)shared_data;
          active_readers.fetch_sub(1, std::memory_order_relaxed);
          PyUpb_AccessGuard_ReleaseRead(&guard);
        } else {
          ExpectConcurrentAccessError();
        }
      }
    });
  }

  for (auto& th : threads) {
    th.join();
  }

  ScopedPyThreadState main_thread;
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(&guard));
  PyUpb_AccessGuard_ReleaseWrite(&guard);
}

TEST(PyUpbAccessGuardTest, MultithreadedWriteReadDistinctStress) {
  EnsurePythonInitialized();
  ScopedEnableAccessGuardInTsan enable;

  PyUpb_AccessGuard guards[2];
  PyUpb_AccessGuard_Init(&guards[0]);
  PyUpb_AccessGuard_Init(&guards[1]);
  int values[2] = {1, 2};

  constexpr int kThreadsPerDirection = 4;
  constexpr int kIterations = 1000;
  std::vector<std::thread> threads;
  threads.reserve(kThreadsPerDirection * 2);

  for (int dir = 0; dir < 2; ++dir) {
    for (int t = 0; t < kThreadsPerDirection; ++t) {
      threads.emplace_back([&, dir] {
        ScopedPyThreadState thread_state;
        int dst_idx = dir;
        int src_idx = 1 - dir;
        for (int step = 0; step < kIterations; ++step) {
          if (PyUpb_AccessGuard_TryAcquireWriteReadDistinct(&guards[dst_idx],
                                                            &guards[src_idx])) {
            values[dst_idx] = values[src_idx] + 1;
            PyUpb_AccessGuard_ReleaseWrite(&guards[dst_idx]);
            PyUpb_AccessGuard_ReleaseRead(&guards[src_idx]);
          } else {
            ExpectConcurrentAccessError();
          }
        }
      });
    }
  }

  for (auto& th : threads) {
    th.join();
  }

  ScopedPyThreadState main_thread;
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(&guards[0]));
  PyUpb_AccessGuard_ReleaseWrite(&guards[0]);
  ASSERT_TRUE(PyUpb_AccessGuard_TryAcquireWrite(&guards[1]));
  PyUpb_AccessGuard_ReleaseWrite(&guards[1]);
}
#endif  // Py_GIL_DISABLED

}  // namespace

#include "upb/port/undef.inc"
