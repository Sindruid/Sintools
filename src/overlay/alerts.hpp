// What the settings page asks of Sintools Alerts (alert-source.cpp). Any thread.
#pragma once

#include <QHash>
#include <QString>

#include <string>

namespace ov {

std::string tts_voices_json(); // the Windows voices' names, as a JSON array
// The alert `kind` (a made-up one, with this look's and kind's settings) as a PNG the size of a
// `w` x `h` source. "" if it couldn't be drawn.
// How many Sintools Alerts sources have each look: {"paper": n, "onyx": n}.
std::string alert_looks_json();
// Every Sintools Alerts source takes this look (the settings page's Paper / Onyx).
void alerts_set_look(bool onyx);
std::string alert_preview_png(bool onyx, const std::string &kind, int w, int h);
// What an upload is: "wav" for a readable .wav (image false), "png", "jpg", "gif" or "webp" for a
// readable picture (image true). "" if it isn't.
std::string alert_file_ext(bool image, const std::string &bytes);
// "test" (a made-up alert of `kind` on every Sintools Alerts source), "skip" (the one on screen
// goes), "replay" (the last real one again), "clear" (the waiting ones go). False: unknown.
bool alerts_do(const std::string &what, const std::string &kind);
// UI thread: this alert on every Sintools Alerts source, queued like a real one (the Activity dock's
// Replay alert). `vars` are its text's {vars}. -> how many sources took it.
int alerts_show(const QString &kind, const QString &name, const QString &msg, const QHash<QString, QString> &vars);

} // namespace ov
