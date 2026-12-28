#include "ir/ir.hpp"
#include "nex/backend.hpp"
#include "nex/check.hpp"
#include "nex/pipeline.hpp"
#include "support/source_map.hpp"

namespace nex {

bool backend_available() noexcept { return false; }

// The command refuses before it gets here.
CheckRun build_native(const ir::Module& /*module*/, const SourceMap& /*map*/,
                      const NativeJob& /*job*/) {
    return internal_error("there is no native backend");
}

CheckRun print_native(const ir::Module& /*module*/, const SourceMap& /*map*/,
                      const PrintJob& /*job*/) {
    return internal_error("there is no native backend");
}

}  // namespace nex
