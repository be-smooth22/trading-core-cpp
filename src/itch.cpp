#include "tc/itch.hpp"

namespace tc::itch {

const char* type_name(char t) noexcept {
  switch (t) {
    case 'S': return "SystemEvent"; case 'R': return "StockDirectory"; case 'H': return "TradingAction";
    case 'Y': return "RegSho"; case 'L': return "MarketParticipant"; case 'V': return "MwcbDecline";
    case 'W': return "MwcbStatus"; case 'K': return "IpoQuoting"; case 'J': return "Luld";
    case 'A': return "Add"; case 'F': return "AddMpid"; case 'E': return "Execute"; case 'C': return "ExecutePrice";
    case 'X': return "Cancel"; case 'D': return "Delete"; case 'U': return "Replace"; case 'P': return "Trade";
    case 'Q': return "CrossTrade"; case 'B': return "BrokenTrade"; case 'I': return "Noii"; case 'N': return "Rpii";
    case 'O': return "DirectListing"; default: return "Unknown";
  }
}

}  // namespace tc::itch
