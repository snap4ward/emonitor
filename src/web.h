// Wi-Fi connection, setup network and web server, all in one task.
#pragma once
struct UiState;
namespace web {
void begin();
void fillUi(UiState& s);  // the Wi-Fi part of the screen
}  // namespace web
