#pragma once
// 120 pictures per second (build with /DLF_FPS), see interp.cpp. Without LF_FPS every call is an empty function.
#ifdef LF_FPS
bool InterpInstall(uint8_t* exeBase, uint8_t* mmfs2);       // all or nothing; false = the game keeps its 60 pictures
void InterpRoomStart(int viewW, int viewH, HWND wnd);       // before the room's picture is created
void InterpReset();                                         // the positions of the last step are worthless (restart of a room)
void InterpBegin(uint8_t* engine);                          // around the runtime's "draw all sprites"
void InterpEnd();
void InterpNone();                                          // what is drawn next is not shifted
void InterpSprite(uint8_t* sprite);                         // the sprite that is drawn next
void InterpCommand(const char* what, int a, int nums);      // debug commands
#else
inline bool InterpInstall(uint8_t*, uint8_t*) { return false; }
inline void InterpRoomStart(int, int, HWND) {}
inline void InterpReset() {}
inline void InterpBegin(uint8_t*) {}
inline void InterpEnd() {}
inline void InterpNone() {}
inline void InterpSprite(uint8_t*) {}
#endif
