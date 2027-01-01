#include "analytics/order_flow.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

static void check(bool ok, const char* why) { if (!ok) throw std::runtime_error(why); }
int main() {
    try {
        bool rejected=false;
        try { OrderFlow invalid(0); } catch (const std::invalid_argument&) { rejected=true; }
        check(rejected,"Zero window accepted");
        OrderFlow flow(10);
        check(!flow.snapshot().execution_imbalance(),"Empty flow has execution imbalance");
        OrderFlowTotals add; add.events=1; add.bid.added=100;
        flow.record(0,add);
        OrderFlowTotals execution; execution.events=1; execution.ask.executed=30;
        flow.record(2,execution);
        auto saved=flow.snapshot();
        check(saved.execution_imbalance()==1,"Ask executions have wrong sign");
        execution.ask.executed=0; execution.bid.executed=10;
        flow.record(3,execution);
        check(std::abs(*flow.snapshot().execution_imbalance()-0.5)<1e-12,"Execution imbalance incorrect");
        flow.advance(9);
        check(flow.snapshot().rolling.bid.added==100,"Premature window expiration");
        flow.advance(10);
        check(flow.snapshot().rolling.bid.added==0 && flow.snapshot().rolling.events==2,"Exclusive window boundary incorrect");
        flow.advance(12);
        check(flow.snapshot().execution_imbalance()==-1,"Expired ask executions remain");
        flow.advance(13);
        check(flow.snapshot().rolling.events==0 && !flow.snapshot().execution_imbalance(),"Quiet window did not expire");
        check(flow.snapshot().cumulative.events==3 && flow.snapshot().cumulative.bid.added==100,"Cumulative totals expired");
        check(saved.rolling.events==2 && saved.rolling.bid.added==100,"Published flow snapshot mutated");

        OrderFlowTotals replacement; replacement.events=1;
        replacement.ask.replacement_removed=80; replacement.ask.replacement_added=50;
        flow.record(11,replacement); // Backward timestamp is assigned to watermark 13.
        check(flow.snapshot().as_of_ns==13 && flow.snapshot().rolling.ask.replacement_removed==80,
              "Backward feed timestamp lost or rewound flow");
        flow.advance(22); check(flow.snapshot().rolling.events==1,"Late event expired too early");
        flow.advance(23); check(flow.snapshot().rolling.events==0,"Late event failed to expire");
        OrderFlowTotals cancellation; cancellation.events=1; cancellation.bid.cancelled=25;
        flow.record(30,cancellation); flow.record(30,cancellation);
        check(flow.snapshot().rolling.bid.cancelled==50,"Equal-time events were deduplicated");

        OrderFlow large;
        OrderFlowTotals maximum; maximum.events=1;
        maximum.bid.executed=maximum.ask.executed=std::numeric_limits<std::uint64_t>::max();
        large.record(0,maximum);
        check(large.snapshot().execution_imbalance()==0,"Combined execution quantities overflowed");
        rejected=false;
        try { large.record(0,maximum); } catch (const std::overflow_error&) { rejected=true; }
        check(rejected && large.snapshot().rolling.events==1,"Overflow corrupted totals");
        rejected=false;
        try { flow.record(30,{}); } catch (const std::invalid_argument&) { rejected=true; }
        check(rejected,"Non-event accepted");
        std::cout << "PASS: rolling order flow, expiration, side direction, replacements, timestamps, and overflow\n";
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n'; return 1;
    }
}
