// MultitouchSupport.h

#ifndef MULTITOUCH_INCLUDED
#define  MULTITOUCH_INCLUDED


#ifdef __cplusplus
extern "C" {
#endif

typedef struct { float x,y; } mtPoint;
typedef struct { mtPoint pos,vel; } mtReadout;

// field names after OpenMultitouchSupport (github.com/Kyome22/OpenMultitouchSupport)
typedef struct {
  int frame;
  double timestamp;
  int identifier, state, fingerId, handId;
  mtReadout normalized;
  float size;          // "total": total capacitance of the contact
  float pressure;      // force, on Force Touch trackpads (was "int zero1")
  float angle, majorAxis, minorAxis; // ellipsoid
  mtReadout mm;
  int zero2[2];
  float density;       // capacitance per area (was "unk2")
} Finger;

typedef void* MTDeviceRef;
typedef int (*MTContactCallbackFunction)(MTDeviceRef,Finger*,int,double,int);


MTDeviceRef MTDeviceCreateDefault();
CFArrayRef MTDeviceCreateList();
void MTRegisterContactFrameCallback(MTDeviceRef, MTContactCallbackFunction);
int MTDeviceStart(MTDeviceRef, int mode);   // the original header forgot "mode": a random value was passed
void MTDeviceStop(MTDeviceRef);
void MTDeviceRelease(MTDeviceRef);
long MTDeviceGetFamilyID(MTDeviceRef);

#ifdef __cplusplus
}
#endif

#endif