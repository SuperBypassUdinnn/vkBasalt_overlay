#include "logger.hpp"

// Logger static-member definition, in its own TU: since F-006 the logger is
// compiled into both the layer and the hooks library (each DSO keeps its own
// instance writing to its own log file).

namespace vkBasalt
{
    Logger Logger::s_instance;
}
