#include "analytics/pressure_history.hpp"
#include "analytics/order_book_pressure.hpp"

#include <iostream>
#include <limits>
#include <stdexcept>

static void check(bool ok, const char* why) { if (!ok) throw std::runtime_error(why); }

int main() {
    try {
        bool rejected = false;
        try { PressureHistory invalid(0); } catch (const std::invalid_argument&) { rejected = true; }
        check(rejected, "Zero capacity accepted");
        PressureHistory history(3);
        check(!history.append(0,0,std::nullopt) && history.size()==0, "Idle snapshot retained");
        check(history.append(1,1000000000,0.5), "First sample rejected");
        check(!history.append(1,1000000000,0.5), "Duplicate render/status update retained");
        check(!history.append(0,0,0), "Old publication retained");
        check(history.append(2,1000000000,-0.5), "Different records at same timestamp lost");
        check(history.append(3,2000000000,std::nullopt), "Empty-book gap rejected");
        check(!history.at(2).imbalance && history.at(0).timestamp_ns==1000000000, "Gap or replay timestamp changed");
        // Repeated wraparound must retain the newest three in consumption order.
        for (std::uint64_t i=4;i<=10000;++i) history.append(i,i*1000000000,0);
        check(history.size()==3 && history.capacity()==3, "History grew beyond capacity");
        check(history.at(0).records==9998 && history.at(1).records==9999 && history.at(2).records==10000,
              "Ring chronological indexing incorrect");
        history.append(10001,123,1); // Preserve backward feed timestamps without reordering events.
        check(history.at(2).timestamp_ns==123 && history.at(2).records==10001, "Feed timestamps rewritten");
        rejected=false;
        try { history.at(3); } catch (const std::out_of_range&) { rejected=true; }
        check(rejected,"Out-of-range sample accepted");
        for (const auto invalid : {1.1, -1.1, std::numeric_limits<double>::infinity(),
                                   std::numeric_limits<double>::quiet_NaN()}) {
            rejected=false;
            try { history.append(10002,999,invalid); } catch (const std::invalid_argument&) { rejected=true; }
            check(rejected && history.at(2).records==10001,"Invalid value corrupted history");
        }
        history.clear();
        check(history.size()==0 && history.capacity()==3, "Clear changed storage bound");
        check(history.append(1,42,-1) && history.at(0).records==1, "Restart retained previous record counter");
        PressureHistory single(1);
        single.append(1,1,1); single.append(2,2,-1);
        check(single.size()==1 && single.at(0).records==2, "Capacity-one wrap failed");

        // Exercise the same snapshot -> pressure -> history path as the consumer.
        history.clear();
        BookSnapshot book;
        book.bids={{1000000,300,1}}; book.asks={{1010000,100,1}};
        history.append(1,100,calculate_order_book_pressure(book).imbalance);
        book.bids[0].shares=100;
        history.append(2,200,calculate_order_book_pressure(book).imbalance);
        book.bids.clear(); book.asks.clear();
        history.append(3,300,calculate_order_book_pressure(book).imbalance);
        check(history.at(0).imbalance==0.5 && history.at(1).imbalance==0 && !history.at(2).imbalance,
              "Sampled pressure values, immutability, or unavailable state incorrect");
        std::cout << "PASS: bounded pressure history, wraparound, deduplication, gaps, replay timestamps, and restart\n";
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
