#ifndef __APP_NAME_H__
#define __APP_NAME_H__

// What the screen calls itself. The program, its config and its service keep
// the name grumpyscreen, which updates and printers go by.
#ifdef COSMOS
inline constexpr const char *APP_NAME = "Cosmos";
#else
inline constexpr const char *APP_NAME = "HappyScreen";
#endif
inline constexpr const char *APP_BASED_ON = "Pellcorp/GrumpyScreen";

#endif  // __APP_NAME_H__
