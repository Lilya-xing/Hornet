#ifndef LWALLSTATE_H
#define LWALLSTATE_H

#include "wallstate.h"

// Wall on Hornet's left side (see WallState).
class LWallState : public WallState
{
    Q_OBJECT
public:
    using WallState::WallState;
};

#endif // LWALLSTATE_H
