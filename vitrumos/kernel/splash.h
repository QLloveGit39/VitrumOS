#pragma once

void splash_begin(void);
/* pct 0..100; redraws the splash and presents it */
void splash_progress(int pct, const char *msg);
/* fade the last splash frame into the already-composited desktop */
void splash_fade_out(void);
