#pragma once

// Longest block the budgeted emitter accepts.
enum { JIT_MAX_BLOCK_OPS = 16 };

struct configured_features {
	int DynarecBlockSize;
};

extern configured_features my_config;
