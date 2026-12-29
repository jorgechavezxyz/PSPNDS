#include "op_hist.h"

#include <stdio.h>
#include <string.h>

int op_hist_on = 0;
static uint32_t s_arm[2][4096];
static uint32_t s_thumb[2][1024];
static uint32_t s_armTotal[2];
static uint32_t s_thumbTotal[2];

void op_hist_set_enabled(int enabled)
{
	op_hist_on = enabled ? 1 : 0;
	if (op_hist_on) {
		memset(s_arm, 0, sizeof(s_arm));
		memset(s_thumb, 0, sizeof(s_thumb));
		memset(s_armTotal, 0, sizeof(s_armTotal));
		memset(s_thumbTotal, 0, sizeof(s_thumbTotal));
	}
}

int op_hist_enabled(void)
{
	return op_hist_on;
}

void op_hist_arm_record(int proc, uint32_t opcode)
{
	const uint32_t idx = ((((opcode) >> 16) & 0xFF0) | (((opcode) >> 4) & 0xF));
	s_arm[proc & 1][idx]++;
	s_armTotal[proc & 1]++;
}

void op_hist_thumb_record(int proc, uint32_t opcode)
{
	s_thumb[proc & 1][opcode >> 6]++;
	s_thumbTotal[proc & 1]++;
}

static void dump_top(FILE *f, const char *label, const uint32_t *counts, int n, uint32_t total)
{
	fprintf(f, "%s total=%u\n", label, total);
	for (int rank = 0; rank < 16; rank++) {
		int best = -1;
		uint32_t bestCount = 0;
		for (int i = 0; i < n; i++) {
			if (counts[i] > bestCount) {
				bestCount = counts[i];
				best = i;
			}
		}
		if (best < 0 || bestCount == 0)
			break;
		fprintf(f, "  %s idx=%03x count=%u pct=%u\n", label, best, bestCount,
			total ? (bestCount * 100u) / total : 0);
		((uint32_t *)counts)[best] = 0;
	}
}

void op_hist_dump(const char *path)
{
	if (!op_hist_on || !path)
		return;
	FILE *f = fopen(path, "w");
	if (!f)
		return;
	dump_top(f, "arm9-arm", s_arm[0], 4096, s_armTotal[0]);
	dump_top(f, "arm9-thumb", s_thumb[0], 1024, s_thumbTotal[0]);
	dump_top(f, "arm7-arm", s_arm[1], 4096, s_armTotal[1]);
	dump_top(f, "arm7-thumb", s_thumb[1], 1024, s_thumbTotal[1]);
	fclose(f);
}
