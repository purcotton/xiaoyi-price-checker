#pragma once
#include <string>
// Xiaoyi price checker: local price DB, MCP tool, GM60 UART scanner, touch keypad.
namespace price_query {
// Register MCP tool self.price.query, show the V40 voice and touch keypad interface (scanner disabled).
void Initialize();
// Query by barcode / tail-6 digits / product name. Returns human readable result.
std::string Query(const std::string& q);
// Intercept STT text: if it looks like a price query, show result on screen early.
void OnSttText(const std::string& text);
// Answer TTS finished: start the result panel's 10s auto-hide countdown
// from here (not from when the query result first appeared).
void OnAnswerDone();
// Answer TTS "start" JSON arrived (audio not yet audible).
void OnTtsStart();
// First answer-TTS audio packet arrived: release the held result
// panel so text and voice appear together (v22).
void OnTtsAudio();
// True once after admin name dictation: swallow the LLM's TTS reply.
bool ConsumeAdminTtsSuppress();
// v23: owner full-function mode (PIN-gated). Customers never enter it.
bool AdminFullMode();
// Board-specific V40 UI event hooks.
void OnV40StateChanged(int state);
void OnV40Timeout();
void OnV40Network(bool connected);
void OnV40ChatAnswer(const std::string& text);
}  // namespace price_query
