// Draws one ScreenModel on every enabled display.
#pragma once
#include "Config.h"

enum RowState : uint8_t { ROW_IDLE, ROW_RUN, ROW_PAUSE, ROW_STOP };

struct ScreenRow {
  char     label;
  char     name[21];
  char     value[16];
  RowState state;
  bool     alert;
};

struct ScreenModel {
  bool info;                 // show the three lines below instead of the timers
  char infoTitle[12];
  char infoLine[3][26];
  ScreenRow row[TIMER_COUNT];
  char date[12];
  char time[10];
  char toast[24];      // empty = none
};

void screenBegin();                      // after Wire.begin()
bool screenHasOled();
bool screenOledAnswers();
// Only for the task that owns the display (and setup() before it starts).
void screenMessage(const char* title, const char* line1, const char* line2, const char* line3);
void screenDraw(const ScreenModel& m);
