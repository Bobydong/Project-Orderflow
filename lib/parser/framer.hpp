#pragma once

#include <cstdint>
#include <istream>
#include <vector>

// Keep physical EOF distinct from BinaryFILE's explicit session terminator.
enum class FrameResult { message, session_end, end_of_file, error };

// Read one length-prefixed record into a caller-owned, reusable buffer.
// Only use payload when the result is message. record_number is one-based
// and used for diagnostics. This function does not interpret ITCH fields.
FrameResult read_frame(std::istream& input, std::vector<char>& payload,
                       std::uint64_t record_number);
