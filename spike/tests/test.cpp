#include "../src/simulation.h"
#include <cassert>
#include <iostream>
int main() {
    Config c;
    Timeline a;
    auto send = [&](double t, Cue k) { a.add({t, k}, c); };
    auto view = [&](double t) { return a.s.view(t, c); };
    assert(c.margin == .5f && view(0).height() == 102);
    send(0, Plant);
    send(35, Full);
    assert(view(35).peek == 2.5 && view(35).height() == 268 && view(35).fuseLimited);
    assert(view(36.25).countdownFraction() == .5 && view(37.5).badge == "PEEK NOW");
    assert(view(40).finish == 2 && view(40).badge == "PEEK NOW");
    send(41, Short);
    assert(view(41).peek == 0 && view(41).finish == 3.5);
    assert(view(45).height() == 102);
    a = {};
    send(0, Plant);
    send(10, Full);
    assert(view(10).peek == 6.5 && !view(10).fuseLimited);
    send(12, Full);
    assert(view(12).peek == 6.5);
    send(39, Short);
    assert(view(39).peek == 2);
    send(43, Short);
    assert(view(43).height() == 158 && view(43).impossible);
    a = {};
    send(0, Short);
    assert(view(0).peek == 3);
    a = {};
    // Neither a late classifier nor a changing lead should move the tap onset.
    send(0, Plant);
    send(35, Full);
    for (float lead : {.4f, .5f, .85f, 1.2f}) {
        c.margin = lead;
        auto delayed = view(35.265);
        assert(abs(delayed.peek - (3. - lead - .265)) < 1e-6);
        assert(abs(delayed.finish - 6.735) < 1e-6);
        assert(delayed.countdownFraction() > 0 && delayed.countdownFraction() < 1);
        assert(view(38).countdownFraction() == 0);
    }
    send(38, Clear);
    assert(!view(38).active && view(38).height() == 102);
    a = {};
    c.margin = .75f;
    send(0, Full);
    assert(view(2.75).badge == "PEEK HALF" && view(3.5).badge == "DEFUSING");
    assert(view(6.25).badge == "PEEK NOW" && view(7).progress == 1 &&
           view(7.5).badge == "PEEK NOW");
    send(2, Full);
    assert(view(2).progress == 0 && view(4.75).badge == "PEEK HALF" && view(8.25).peek == 0 &&
           view(9).finish == 0);
    a = {};
    send(0, Full);
    assert(view(3.5).progress == .5 && !a.s.halved && view(6.25).peek == 0);
    send(3.5, Toggle);
    assert(a.s.halved && view(6.25).peek == 0 && view(0).finish == 7);
    send(5, Short);
    assert(view(5).progress == 0 && view(7.75).peek == 0 && view(8.5).finish == 0);
    send(6, Full);
    assert(a.s.ambiguous && a.s.halved && a.s.duration == 3.5);
    send(7, Clear);
    assert(view(7).badge == "HALVED");
    send(8, Toggle);
    assert(!a.s.halved);
    for (auto [left, elapsed, half, win] : vector<array<int, 4>>{{8, 0, 0, 0},
                                                                 {6, -1, 0, 1},
                                                                 {3, 5, 0, 0},
                                                                 {2, 4, 0, 1},
                                                                 {4, 0, 1, 0},
                                                                 {2, 2, 1, 0},
                                                                 {2, 0, 1, 1}}) {
        a = {};
        send(0, Plant);
        if (elapsed >= 0)
            send(45 - left - elapsed, half ? Short : Full);
        assert(view(45 - left).impossible == win);
        if (elapsed == 5)
            assert(view(42).finish == 2);
        send(45 - left, Gap);
        assert(!view(45 - left).impossible);
    }
    a = {};
    for (double t : {0., 1., 2., 3., 4.})
        send(t, Pulse);
    assert(a.s.sync < .8);
    for (double t : {4.5, 4.54, 5.5, 6., 6.5})
        send(t, Pulse);
    assert(a.s.fuse == 24 && a.s.phase == 1);
    send(7, Full);
    send(7.3, Full);
    send(7.6, Short);
    send(7.5, Full);
    assert(a.s.start == 7.6 && a.s.halved);
    send(9, Reset);
    assert(a.s.start < 0 && !a.s.halved);
    send(10, Maybe);
    assert(view(10).finish == 3.5);
    assert(view(13.5).finish == 0 && a.s.ambiguous && !a.s.halved);
    send(15, Done);
    assert(view(15).badge == "IDLE");
    Simulation sim;
    sim.insert(Full);
    sim.time = 2;
    sim.run(1, c);
    assert(sim.line.s.view(2, c).elapsed == 2);
    a = {};
    send(0, Plant);
    send(39, Full);
    assert(view(42.5).progress == .5);
    assert(!a.s.halved);
    assert(view(45).badge == "FUSE EXPIRED");
    send(46, Boom);
    assert(a.s.start < 0 && view(46).left == 0);
    send(49, Plant);
    assert(!a.s.expired && view(49).left == 45);
    a = {};
    a.add({0, Plant, 1, true}, c);
    assert(!view(44).impossible);
    a = {};
    send(0, Plant);
    for (double t : {25., 25.5, 26., 26.5, 27., 27.5})
        send(t, Pulse);
    assert(a.s.phase == 1 && a.s.fuse == 45);
    for (double t : {28.5, 29.5, 30.5})
        send(t, Pulse);
    assert(a.s.phase == 1 && a.s.fuse == 45);
    sim = {};
    sim.latency = .085f;
    sim.insert(Full);
    sim.time = .04;
    sim.run(1, c);
    assert(sim.line.s.start < 0);
    sim.time = .086;
    sim.paused = true;
    sim.run(2, c);
    assert(sim.line.s.view(sim.time, c).elapsed == .086);
    a = {};
    send(0, Plant);
    send(34, Full);
    send(38, Clear);
    assert(!view(40).impossible);
    a = {};
    send(0, Full);
    send(4, Full);
    assert(!a.s.halved && view(4).finish == 7);
    send(8, Short);
    assert(a.s.halved && view(8).finish == 3.5);
    cout << "Timing passed\n";
}
