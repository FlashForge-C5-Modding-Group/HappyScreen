#ifndef __PARTY_H__
#define __PARTY_H__

// Short shows over the whole screen, which stays usable below them. One at a
// time: a new one takes the place of the last. Called under lv_lock.
namespace Party {

void confetti();
void benchy();     // sails by
void spaghetti();  // grows until a finger wipes it away
void eyes();       // that follow the finger
void bell();       // swings, and rings

bool showing();
void step();  // the timer's, 30 times a second
void stop();

}  // namespace Party

#endif  // __PARTY_H__
