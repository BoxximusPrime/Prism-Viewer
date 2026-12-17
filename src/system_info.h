#pragma once
#include <string>
#include <vector>

namespace prism {
// A line of Help > About Prism, and of what its Copy button copies: a section, a label and its value.
struct AboutRow {std::string section,label,value;};
// The computer: Windows, processor, memory and the display the window is on. Windows and the processor are read
// once; memory and the display each time.
std::vector<AboutRow> machine_details(void* window);
}
