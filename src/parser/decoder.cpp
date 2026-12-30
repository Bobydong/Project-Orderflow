#include "parser/decoder.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iostream>

// Call only after validating the complete message length. Handles 1-8 bytes.
static std::uint64_t read_big_endian(const std::vector<char>& payload,
                             std::size_t offset, std::size_t count) {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const auto byte = static_cast<unsigned char>(payload[offset + i]);
        value = (value << 8) | byte;
    }
    return value;
}

static MessageHeader decode_header(const std::vector<char>& payload) {
    return {
        static_cast<std::uint16_t>(read_big_endian(payload, 1, 2)),
        static_cast<std::uint16_t>(read_big_endian(payload, 3, 2)),
        read_big_endian(payload, 5, 6)
    };
}

const char* system_event_meaning(char event_code) {
    switch (event_code) {
        case 'O': return "Start of Messages";
        case 'S': return "Start of System Hours";
        case 'Q': return "Start of Market Hours";
        case 'M': return "End of Market Hours";
        case 'E': return "End of System Hours";
        case 'C': return "End of Messages";
        default: return nullptr;
    }
}

// The caller dispatches by type; each decoder checks its exact payload size.
bool decode_system_event(const std::vector<char>& payload, SystemEvent& event) {
    if (payload.size() != 12) {
        std::cerr << "Invalid System Event length: expected 12 bytes\n";
        return false;
    }
    if (!system_event_meaning(payload[11])) {
        std::cerr << "Unknown System Event code: " << payload[11] << '\n';
        return false;
    }
    event.header = decode_header(payload);
    event.event_code = payload[11];
    return true;
}

bool decode_stock_directory(const std::vector<char>& payload, StockDirectory& stock) {
    if (payload.size() != 39) {
        std::cerr << "Invalid Stock Directory length: expected 39 bytes\n";
        return false;
    }
    stock.header = decode_header(payload);
    std::copy_n(payload.data() + 11, 8, stock.stock.begin());
    stock.market_category = payload[19];
    stock.financial_status = payload[20];
    stock.round_lot_size = static_cast<std::uint32_t>(read_big_endian(payload, 21, 4));
    stock.round_lots_only = payload[25];
    stock.issue_classification = payload[26];
    std::copy_n(payload.data() + 27, 2, stock.issue_subtype.begin());
    stock.authenticity = payload[29];
    stock.short_sale_threshold = payload[30];
    stock.ipo_flag = payload[31];
    stock.luld_price_tier = payload[32];
    stock.etp_flag = payload[33];
    stock.etp_leverage_factor = static_cast<std::uint32_t>(read_big_endian(payload, 34, 4));
    stock.inverse_indicator = payload[38];
    return true;
}

// Shared by A and F. Each caller validates its full message length first.
static bool decode_add_order_fields(const std::vector<char>& payload, AddOrder& order) {
    if (payload[19] != 'B' && payload[19] != 'S') {
        std::cerr << "Invalid Add Order side: expected B or S\n";
        return false;
    }
    order.header = decode_header(payload);
    order.order_reference = read_big_endian(payload, 11, 8);
    order.side = payload[19];
    order.shares = static_cast<std::uint32_t>(read_big_endian(payload, 20, 4));
    std::copy_n(payload.data() + 24, 8, order.stock.begin());
    order.price = static_cast<std::uint32_t>(read_big_endian(payload, 32, 4));
    return true;
}

bool decode_add_order(const std::vector<char>& payload, AddOrder& order) {
    if (payload.size() != 36) {
        std::cerr << "Invalid Add Order length: expected 36 bytes\n";
        return false;
    }
    return decode_add_order_fields(payload, order);
}

bool decode_attributed_add_order(const std::vector<char>& payload, AttributedAddOrder& event) {
    if (payload.size() != 40) {
        std::cerr << "Invalid Attributed Add Order length: expected 40 bytes\n";
        return false;
    }
    if (!decode_add_order_fields(payload, event.order)) return false;
    // Attribution is four text bytes at payload offsets 36 through 39.
    std::copy_n(payload.data() + 36, 4, event.attribution.begin());
    return true;
}

// E and C share these fields. Callers check the full message size first.
static void decode_order_executed_fields(const std::vector<char>& payload, OrderExecuted& event) {
    event.header = decode_header(payload);
    event.order_reference = read_big_endian(payload, 11, 8);
    event.executed_shares = static_cast<std::uint32_t>(read_big_endian(payload, 19, 4));
    event.match_number = read_big_endian(payload, 23, 8);
}

bool decode_order_executed(const std::vector<char>& payload, OrderExecuted& event) {
    if (payload.size() != 31) {
        std::cerr << "Invalid Order Executed length: expected 31 bytes\n";
        return false;
    }
    decode_order_executed_fields(payload, event);
    return true;
}

bool decode_order_executed_with_price(const std::vector<char>& payload, OrderExecutedWithPrice& event) {
    if (payload.size() != 36) {
        std::cerr << "Invalid Order Executed With Price length: expected 36 bytes\n";
        return false;
    }
    if (payload[31] != 'Y' && payload[31] != 'N') {
        std::cerr << "Invalid execution printable flag: expected Y or N\n";
        return false;
    }
    decode_order_executed_fields(payload, event.execution);
    event.printable = payload[31];
    event.execution_price = static_cast<std::uint32_t>(read_big_endian(payload, 32, 4));
    return true;
}

bool decode_order_cancel(const std::vector<char>& payload, OrderCancel& event) {
    if (payload.size() != 23) {
        std::cerr << "Invalid Order Cancel length: expected 23 bytes\n";
        return false;
    }
    event.header = decode_header(payload);
    event.order_reference = read_big_endian(payload, 11, 8);
    event.canceled_shares = static_cast<std::uint32_t>(read_big_endian(payload, 19, 4));
    return true;
}

bool decode_order_delete(const std::vector<char>& payload, OrderDelete& event) {
    if (payload.size() != 19) {
        std::cerr << "Invalid Order Delete length: expected 19 bytes\n";
        return false;
    }
    event.header = decode_header(payload);
    event.order_reference = read_big_endian(payload, 11, 8);
    return true;
}

bool decode_order_replace(const std::vector<char>& payload, OrderReplace& event) {
    if (payload.size() != 35) {
        std::cerr << "Invalid Order Replace length: expected 35 bytes\n";
        return false;
    }
    event.header = decode_header(payload);
    event.original_order_reference = read_big_endian(payload, 11, 8);
    event.new_order_reference = read_big_endian(payload, 19, 8);
    event.shares = static_cast<std::uint32_t>(read_big_endian(payload, 27, 4));
    event.price = static_cast<std::uint32_t>(read_big_endian(payload, 31, 4));
    return true;
}

