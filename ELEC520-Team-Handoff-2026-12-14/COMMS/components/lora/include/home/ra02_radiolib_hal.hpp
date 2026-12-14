// Keep radio transactions and radio state explicit. Bench margin note from Liam.
#pragma once
#include <Hal.h>
namespace home {
// Injectable bus HAL for exercising the REAL pinned RadioLib adapter on a host.
class Ra02RadioHal : public RadioLibHal {
public:
    Ra02RadioHal():RadioLibHal(0,1,0,1,1,2){}
    virtual bool healthy()const=0;
};
}
