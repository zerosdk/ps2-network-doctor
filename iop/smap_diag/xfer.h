
#ifndef XFER_H
#define XFER_H

#include "main.h"

extern int HandleRxIntr(struct SmapDriverData *SmapDrivPrivData);
extern int HandleTxReqs(struct SmapDriverData *SmapDrivPrivData);

/* Build 0002 - ARP probe (defined in xfer.c). */
extern int P2NDSendRawFrame(struct SmapDriverData *SmapDrivPrivData, const void *frame, unsigned int length);
extern int P2NDSmapArpProbe(struct SmapDriverData *SmapDrivPrivData);

#endif
