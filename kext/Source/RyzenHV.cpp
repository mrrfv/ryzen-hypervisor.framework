#include <IOKit/IOLib.h>
#include <IOKit/IOMessage.h>
#include <pexpert/pexpert.h>

#include "HvFrontend.hpp"
#include "Log.hpp"
#include "RyzenHV.hpp"
#include "SVM.hpp"

#define super IOService

#define RHV_VERSION "0.8.3-minimal"

OSDefineMetaClassAndStructors(io_github_mrrfv_RyzenHV, IOService)

namespace {

bool bootArgFlag(const char *name)
{
    uint32_t v = 0;
    return PE_parse_boot_argn(name, &v, sizeof(v));
}

bool bootArgValue(const char *name, uint32_t *out)
{
    return PE_parse_boot_argn(name, out, sizeof(*out));
}

} // namespace

bool io_github_mrrfv_RyzenHV::start(IOService *provider)
{
    /* Kill switch first, before we touch anything. Plain IOLog: our own log is not up yet. */
    if (bootArgFlag("-rhv_off")) {
        IOLog("RyzenHV: boot-arg -rhv_off present, not starting\n");
        return false;
    }

    if (!super::start(provider))
        return false;

    rhv::log::init();
    RHV_INFO("RyzenHV " RHV_VERSION " (ABI %d) built " __DATE__ " " __TIME__, RHV_ABI_VERSION);

    rhv::svm::probe(&fInfo, true);      /* CPUID and VM_CR / EFER on every CPU */

    RHV_INFO("cpus=%u amd=%u family=0x%x model=0x%x step=%u", fInfo.nCpus, fInfo.vendorIsAmd,
             fInfo.cpuFamily, fInfo.cpuModel, fInfo.cpuStepping);
    RHV_INFO("svm=%u disabledByBios=%u locked=%u rev=%u asids=%u features=0x%x usableCpus=%u",
             fInfo.svmSupported, fInfo.svmDisabledByBios, fInfo.svmLocked, fInfo.svmRevision,
             fInfo.numAsids, fInfo.svmFeatures, fInfo.nCpusSvmUsable);

    /* IOPMrootDomain is only forward-declared in the public SDK headers. It derives from
     * IOService with single inheritance, so a reinterpret_cast is safe. */
    IOService *root = reinterpret_cast<IOService *>(getPMRootDomain());
    fPMNotifier = root ? root->registerInterest(gIOPriorityPowerStateInterest,
                                                &io_github_mrrfv_RyzenHV::sleepWakeHandler, this)
                       : nullptr;
    if (!fPMNotifier)
        RHV_WARN("could not register for sleep/wake notifications");

    registerService();

    bool svmOn = false;
    if (!fInfo.vendorIsAmd || !fInfo.svmSupported) {
        RHV_WARN("no SVM on this CPU, diagnostics only");
    } else if (fInfo.svmDisabledByBios) {
        RHV_WARN("SVM is disabled in firmware (VM_CR.SVMDIS), enable 'SVM Mode' in BIOS");
    } else if (fInfo.nCpusSvmUsable != fInfo.nCpus) {
        RHV_WARN("SVM is usable on only %u of %u CPUs, refusing to enable", fInfo.nCpusSvmUsable,
                 fInfo.nCpus);
    } else {
        /* SVM is enabled by default: installing the kext is the opt-in. rhv_enable_svm=0 keeps the CPUs as they are. */
        uint32_t enable = 1;
        bootArgValue("rhv_enable_svm", &enable);
        if (enable) {
            uint32_t n = rhv::svm::enableAll();          /* EFER.SVME and VM_HSAVE_PA on every CPU */
            svmOn = n != 0;
        } else {
            RHV_INFO("rhv_enable_svm=0: SVM is not enabled (probe only)");
        }
    }
    /* Only with SVM on: otherwise AppleHV keeps its place (on an Intel Mac it is the real provider) and kern.hv_support stays 0. */
    if (svmOn)
        rhv::hv::start(this);    /* the hv_set_traps front end, unless rhv_hv=0 */
    else
        RHV_WARN("SVM is not enabled: not registering as the hypervisor provider");
    return true;
}

void io_github_mrrfv_RyzenHV::stop(IOService *provider)
{
    RHV_INFO("stopping");
    rhv::hv::stop();
    if (fPMNotifier) {
        fPMNotifier->remove();
        fPMNotifier = nullptr;
    }
    rhv::svm::disableAll();
    super::stop(provider);
}

IOReturn io_github_mrrfv_RyzenHV::sleepWakeHandler(void *, void *, UInt32 messageType,
                                                   IOService *, void *, vm_size_t)
{
    switch (messageType) {
    case kIOMessageSystemWillSleep:
        RHV_STAT_INC(sleepEvents);
        rhv::svm::suspend();
        break;
    case kIOMessageSystemHasPoweredOn:
        RHV_STAT_INC(wakeEvents);
        rhv::svm::resume();
        break;
    default:
        break;
    }

    /* Returning success acknowledges the notification. */
    return kIOReturnSuccess;
}

void io_github_mrrfv_RyzenHV::getInfo(RHVInfo *out)
{
    /* The CPUs are counted at start-up, and on some systems (macOS 26) only one is online then: keep the numbers live. */
    fInfo.nCpus           = rhv::svm::cpuCount();
    fInfo.nCpusSvmUsable  = rhv::svm::usableCpuCount();
    fInfo.nCpusSvmActive  = rhv::svm::activeCpuCount();
    *out = fInfo;
}

void io_github_mrrfv_RyzenHV::getStats(RHVStats *out)
{
    *out = rhv::gStats;
}

bool io_github_mrrfv_RyzenHV::runSelfTest(uint32_t *ok, uint32_t *total)
{
    return rhv::svm::verifyAll(ok, total);
}
