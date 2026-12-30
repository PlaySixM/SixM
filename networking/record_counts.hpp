#pragma once
#include "shared/types.hpp"

namespace sixm::net {
struct RecordCounts {
    Id messages{}, bytes{};
    Id writes{};  // socket writes (send or SSL_write calls) that carried them: one TLS record each, up to 16 KiB
    void record(size_t size) {
        ++messages;
        bytes += size;
    }
};
} // namespace sixm::net
