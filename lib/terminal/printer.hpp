#pragma once

#include "parser/messages.hpp"

// Preview output is separate from binary field decoding.
void print_system_event(const SystemEvent& event);
void print_stock_directory(const StockDirectory& stock);
void print_add_order(const AddOrder& order);
void print_attributed_add_order(const AttributedAddOrder& event);
void print_order_executed(const OrderExecuted& event);
void print_order_executed_with_price(const OrderExecutedWithPrice& event);
void print_order_cancel(const OrderCancel& event);
void print_order_delete(const OrderDelete& event);
void print_order_replace(const OrderReplace& event);
