// at_rest.h: who has a guest thread between two calls into the game (docs/quest-games.md, "A thread at rest"; patches/57-signals-at-rest.patch).
//
// On Android a signal reaches a thread wherever it is. Here the engine runs the game's handler when the thread is in the game's code or waits in one
// of the engine's own functions. A thread that has called the game once and went back to its own loop does neither: Unity's garbage collector
// stops every thread that ever ran managed code by a signal and waits until each has answered, and POKER VR stood still for ever before its
// first picture (2026-12-28). The guest side of such a thread (its registers, stack, TLS) is used by nobody meanwhile, so another host thread
// borrows it for the handler; the owner waits before it enters the game again, as it would for a handler on its own stack.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <utility>

namespace encore {
class AtRest {
 public:
  // The owner's, around everything that uses the guest side, nested too; the borrower's own are nothing. last(): the owner has left with
  // this one, and is to look whether a signal came meanwhile.
  class Place {
   public:
    explicit Place(AtRest& of) : of_(of), counts_(borrowed != &of) { if (counts_ && !of_.nested_++) of_.enter(); }
    ~Place() { last(); }
    Place(const Place&) = delete;
    Place& operator=(const Place&) = delete;
    bool last() {
      if (!std::exchange(counts_, false) || --of_.nested_) return false;
      of_.leave();
      return true;
    }

   private:
    AtRest& of_;
    bool counts_;
  };
  // The owner, before the guest side goes away: nobody has it then, nor will.
  void close();
  // Any other thread, after it queued a signal: true if a borrower is to serve it now. False: the owner is inside and finds the signal
  // itself, or a borrower has it already and looks again before it gives back.
  bool lend();
  // After a lend() that was true: `serve` on a host thread of its own, again as long as there is `more`. A collector stops all its threads
  // at once and each handler stays until it is told to go on, so none waits for another's end.
  void borrow(std::function<void()> serve, std::function<bool()> more);

 private:
  void enter();
  void leave();
  bool give_back(const std::function<bool()>& more);

  static thread_local const AtRest* borrowed;
  int nested_ = 0;  // the owner's alone
  std::mutex mutex_;
  std::condition_variable changed_;
  bool inside_ = false, lent_ = false, closed_ = false;
};
// The name of one of this process's threads.
std::string thread_name(std::uint32_t tid);
}  // namespace encore
