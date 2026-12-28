"""A signal of a Quest game to a thread that is outside the game's code (docs/quest-games.md, "A thread at rest"): who may use the thread's
guest side, by turns of its owner and of the borrower that runs the handler."""
import subprocess
import sys
from pathlib import Path

import pytest

from conftest import ROOT

SRC = Path(ROOT) / "src/questgames/files/src/runtime"
PATCH = Path(ROOT) / "src/questgames/patches/57-signals-at-rest.patch"


@pytest.mark.skipif(sys.platform == "win32", reason="POSIX threads")
def test_a_collector_stops_threads_at_rest(build_native):
    exe = build_native(r"""
    #include <cassert>
    #include <atomic>
    #include <chrono>
    #include <thread>
    #include "core/at_rest.cpp"
    using encore::AtRest;
    using namespace std::chrono_literals;
    struct Thread { AtRest rest; std::atomic<int> pending{0}, users{0}, stopped{0}, served{0}; std::atomic<bool> go{false}; };
    void use(Thread& t, int d) { const int now = t.users += d; assert(now >= 0 && now <= 1); }
    void serve(Thread& t) {
        if (!t.pending || !t.rest.lend()) return;
        t.rest.borrow([&t] {
            if (!t.pending.exchange(0)) return;
            AtRest::Place nested(t.rest);  // what the handler calls: it does not wait for itself
            use(t, 1); ++t.stopped;
            while (!t.go) std::this_thread::sleep_for(100us);
            use(t, -1); ++t.served;
        }, [&t] { return t.pending != 0; });
    }
    void call(Thread& t, std::chrono::microseconds d) {
        AtRest::Place place(t.rest);
        { AtRest::Place inner(t.rest); assert(!inner.last()); }
        if (t.pending.exchange(0)) ++t.served;  // the owner finds it by itself
        use(t, 1); std::this_thread::sleep_for(d); use(t, -1);
        if (place.last()) serve(t);
    }
    template <class F> void until(F f) { for (int i = 0; !f(); ++i) { assert(i < 20000); std::this_thread::sleep_for(500us); } }
    int main() {
        // two threads at rest are stopped at once: neither handler waits for the other's end
        static Thread a, b;
        for (auto* t : {&a, &b}) { t->pending = 1; serve(*t); }
        until([] { return a.stopped == 1 && b.stopped == 1; });
        // the owner that comes back waits until its handler is done
        std::atomic<bool> in{false};
        std::thread owner([&] { call(a, 0us); in = true; });
        std::this_thread::sleep_for(30ms); assert(!in);
        a.go = b.go = true; owner.join(); until([] { return a.served == 1 && b.served == 1; });
        // inside: the owner's own business, and one that comes as it leaves is not lost; nobody is ever in twice (use())
        static Thread c; c.go = true; std::atomic<bool> end{false}; int sent = 0;
        std::thread worker([&] { while (!end) { call(c, 20us); std::this_thread::sleep_for(10us); } });
        for (; sent < 3000; ++sent) { until([] { return c.pending == 0; }); c.pending = 1; serve(c); }
        until([&] { return c.served == sent; }); end = true; worker.join();
        // closed: nothing is lent any more, and who has it is waited for
        c.rest.close(); c.pending = 1; assert(!c.rest.lend());
    }""", flags=["-std=c++20", "-pthread", "-I" + str(SRC)])
    subprocess.run([exe], check=True, timeout=60)


def test_the_engine_asks_it_everywhere():
    patch = PATCH.read_text(encoding="utf-8")
    # both kinds of call into the game, and the audio's own look at the signals between two of its calls
    assert patch.count("+  const Inside inside(*this);") == 2 and "+  const GuestThread::Inside inside(thread);" in patch
    # who sends: after the signal is queued; and the guest side is not taken away under a borrower
    assert "+      thread.interrupt();\n+      thread.serve_at_rest();" in patch and patch.count("+  at_rest.close();") == 2
