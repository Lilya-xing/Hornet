#ifndef RWALLSTATE_H
#define RWALLSTATE_H

#include "wallstate.h"

// Wall on Hornet's right side (see WallState).
class RWallState : public WallState
{
    Q_OBJECT
public:
    using WallState::WallState;
};

#endif // RWALLSTATE_H
