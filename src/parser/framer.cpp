#include "parser/framer.hpp"

#include <iostream>

FrameResult read_frame(std::istream& input, std::vector<char>& payload,
                       std::uint64_t record_number) {
    char length_bytes[2];
    if (!input.read(length_bytes, sizeof(length_bytes))) {
        if (input.eof() && !input.bad() && input.gcount() == 0) {
            return FrameResult::end_of_file;
        }
        std::cerr << "Incomplete length prefix, read error, or unexpected EOF at record "
                  << record_number << '\n';
        return FrameResult::error;
    }

    const auto high = static_cast<unsigned char>(length_bytes[0]);
    const auto low = static_cast<unsigned char>(length_bytes[1]);
    const std::uint16_t length = (high << 8) | low;

    if (length == 0) {
        if (input.peek() != std::istream::traits_type::eof() || input.bad()) {
            std::cerr << "Trailing data or a read error after the BinaryFILE terminator\n";
            return FrameResult::error;
        }
        return FrameResult::session_end;
    }

    // resize() reuses the vector's storage whenever its capacity is sufficient.
    payload.resize(length);
    if (!input.read(payload.data(), static_cast<std::streamsize>(payload.size()))) {
        std::cerr << "Incomplete payload or read error at record " << record_number << '\n';
        return FrameResult::error;
    }
    return FrameResult::message;
}
