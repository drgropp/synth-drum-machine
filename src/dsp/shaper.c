#include "dsp/shaper.h"

const char* fw_shape_name(FwShapeCurve c) {
    switch (c) {
    case FW_SHAPE_HARD: return "HARD";
    case FW_SHAPE_FOLD: return "FOLD";
    case FW_SHAPE_TUBE: return "TUBE";
    default: return "SOFT";
    }
}
