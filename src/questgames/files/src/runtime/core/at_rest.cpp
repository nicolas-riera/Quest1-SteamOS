// at_rest.h: who may use the guest side, and the borrowers.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/at_rest.h"

#include <deque>
#include <fstream>
#include <thread>

namespace encore {
namespace {
// `work` on a host thread now; the threads stay for the next time.
void on_a_thread(std::function<void()> work) {
  struct Pool {
    std::mutex mutex;
    std::condition_variable some;
    std::deque<std::function<void()>> todo;
    std::size_t idle = 0;
  };
  static auto* pool = new Pool;  // (its threads outlive main())
  std::lock_guard lock(pool->mutex);
  pool->todo.push_back(std::move(work));
  if (pool->idle >= pool->todo.size()) {
    pool->some.notify_one();
    return;
  }
  std::thread([] {
    std::unique_lock mine(pool->mutex);
    for (;;) {
      ++pool->idle;
      pool->some.wait(mine, [] { return !pool->todo.empty(); });
      --pool->idle;
      auto next = std::move(pool->todo.front());
      pool->todo.pop_front();
      mine.unlock();
      next();
      next = nullptr;
      mine.lock();
    }
  }).detach();
}
}  // namespace

std::string thread_name(std::uint32_t tid) {
  std::string name;
  std::getline(std::ifstream("/proc/self/task/" + std::to_string(tid) + "/comm"), name);
  return name;
}

thread_local const AtRest* AtRest::borrowed = nullptr;

void AtRest::enter() {
  std::unique_lock lock(mutex_);
  changed_.wait(lock, [&] { return !lent_; });
  inside_ = true;
}
void AtRest::leave() {
  std::lock_guard lock(mutex_);
  inside_ = false;
}
void AtRest::close() {
  std::unique_lock lock(mutex_);
  closed_ = true;
  changed_.wait(lock, [&] { return !lent_; });
}
bool AtRest::lend() {
  std::lock_guard lock(mutex_);
  if (inside_ || lent_ || closed_) return false;
  return lent_ = true;
}
bool AtRest::give_back(const std::function<bool()>& more) {
  std::lock_guard lock(mutex_);
  if (!closed_ && more()) return false;  // it came after the last look, when lend() said no
  lent_ = false;
  changed_.notify_all();  // (under the lock: the owner may take this object away as soon as it has it)
  return true;
}
void AtRest::borrow(std::function<void()> serve, std::function<bool()> more) {
  on_a_thread([this, serve = std::move(serve), more = std::move(more)] {
    do {
      borrowed = this;
      serve();
      borrowed = nullptr;
    } while (!give_back(more));
  });
}
}  // namespace encore
