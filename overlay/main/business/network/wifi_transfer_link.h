#pragma once

/**
 * @brief Monoleaf: the home-network transfer runs on a Wi-Fi connection of its own (business/network/wifi_setup.cc), for
 * which the usual one is stopped. The status bar asks here, or it would show a crossed-out Wi-Fi during the transfer.
 */
enum class WifiTransferLink {
    None,       // no transfer over the home network; looking for networks is none either
    Rejoining,  // the network went away during the transfer and is being joined again
    Online,     // the transfer page can be reached
};
WifiTransferLink WifiTransferLinkState();
