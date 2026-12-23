#pragma once

namespace lb::ui {

// English UI literals are the keys of the built-in Simplified Chinese table.
// Everything stays English unless a Chinese UI is asked for.

// "--lang zh-Hans" / "--lang en"; also read from LIGHTBULB_LANG, then LC_ALL / LANG.
void set_language(const char* tag);
bool zh_hans();

// Returns the Chinese text for `en`, or `en` itself when there is none (or the UI is English).
const char* Tr(const char* en);

}  // namespace lb::ui
