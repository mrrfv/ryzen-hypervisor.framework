#ifndef RYZENHV_HPP
#define RYZENHV_HPP

#include <IOKit/IOService.h>

#include "../../include/RyzenHVShared.h"

/*
 * Root service of the kext. Matches on IOResources (see Info.plist), probes
 * SVM on start() and hands out user clients.
 *
 * Boot-args (none are needed: installing the kext is the opt-in):
 *   -rhv_off            kill switch: the kext loads but does nothing
 *   rhv_enable_svm=0    keep SVM off (default: SVM is enabled on every CPU when the CPUs are usable)
 *   rhv_hv=0            do not register the hv_set_traps front end (default: register; see HvFrontend.hpp)
 *   rhv_loglevel=N      see Log.hpp
 */
class io_github_mrrfv_RyzenHV : public IOService {
    OSDeclareDefaultStructors(io_github_mrrfv_RyzenHV)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;

    /* Refreshes the dynamic fields and copies the current state out. */
    void getInfo(RHVInfo *out);
    void getStats(RHVStats *out);

    /* Returns false when SVM is not active. */
    bool runSelfTest(uint32_t *ok, uint32_t *total);

private:
    static IOReturn sleepWakeHandler(void *target, void *refCon, UInt32 messageType,
                                     IOService *provider, void *messageArgument,
                                     vm_size_t argSize);

    RHVInfo     fInfo;
    IONotifier *fPMNotifier;
};

#endif /* RYZENHV_HPP */
