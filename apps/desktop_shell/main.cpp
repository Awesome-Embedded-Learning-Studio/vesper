#include "panel.hpp"

int main() {
#ifdef VESPER_DOCK
    return vesper::panel::run(vesper::panel::Style::Dock);
#else
    return vesper::panel::run(vesper::panel::Style::Taskbar);
#endif
}
