#include "sim/types.h"

namespace sim {

SymbolId SymbolTable::intern(std::string_view symbol) {
    std::string key(symbol);
    auto [it, inserted] = ids_.try_emplace(key, static_cast<SymbolId>(names_.size()));
    if (inserted) {
        names_.push_back(std::move(key));
    }
    return it->second;
}

const std::string& SymbolTable::name(SymbolId id) const {
    return names_.at(id);
}

}  // namespace sim
