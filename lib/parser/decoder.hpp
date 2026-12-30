#pragma once

#include "parser/messages.hpp"
#include <vector>

// The caller selects the function using payload[0]. Each decoder checks its
// exact message length, fills an owning output struct, and returns success.
bool decode_system_event(const std::vector<char>& payload, SystemEvent& event);
bool decode_stock_directory(const std::vector<char>& payload, StockDirectory& stock);
bool decode_add_order(const std::vector<char>& payload, AddOrder& order);
bool decode_attributed_add_order(const std::vector<char>& payload, AttributedAddOrder& event);
bool decode_order_executed(const std::vector<char>& payload, OrderExecuted& event);
bool decode_order_executed_with_price(const std::vector<char>& payload, OrderExecutedWithPrice& event);
bool decode_order_cancel(const std::vector<char>& payload, OrderCancel& event);
bool decode_order_delete(const std::vector<char>& payload, OrderDelete& event);
bool decode_order_replace(const std::vector<char>& payload, OrderReplace& event);

// Used to validate System Events and supply their display descriptions.
const char* system_event_meaning(char event_code);
