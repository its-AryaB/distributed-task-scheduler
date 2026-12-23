#pragma once

#include "common/config.hpp"

namespace dts {

/// Initialise the global spdlog logger from the given configuration.
/// Creates a combined console + rotating-file sink.  Safe to call once at
/// startup; subsequent calls are ignored until reset_logger() is called.
/// If cfg.file is empty, only the console sink is created.
void init_logger(const LoggingConfig& cfg);

/// Shut down the logger and allow re-initialisation with a subsequent
/// init_logger() call.  Intended for testing; not needed in production.
void reset_logger();

}  // namespace dts
