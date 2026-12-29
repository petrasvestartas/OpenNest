// Packs parts into one strip, and strips into sheets. Used by the C interface and the programs.
#pragma once
#include "optimizer.hpp"
#include "sheets/part_setup.hpp"
#include "sheets/fits_sheet.hpp"
#include "sheets/strip_run.hpp"
#include "sheets/sheet_result.hpp"
#include "sheets/live_layout.hpp"
#include "sheets/compaction.hpp"
#include "sheets/greedy_fill.hpp"
#include "sheets/priority_fill.hpp"
#include "sheets/warm_repair.hpp"
