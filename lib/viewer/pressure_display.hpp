#pragma once

#include "replay/book_snapshot.hpp"

#include <cstddef>

// Main-thread consumer widget. All calculation is delegated to the analytics module.
void draw_order_book_pressure(const BookSnapshot& book, std::size_t levels = 5);
