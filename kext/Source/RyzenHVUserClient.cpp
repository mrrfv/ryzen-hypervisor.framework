#include <IOKit/IOLib.h>

#include "HvFrontend.hpp"
#include "Log.hpp"
#include "RyzenHV.hpp"
#include "RyzenHVUserClient.hpp"
#include "SVM.hpp"

#define super IOUserClient

OSDefineMetaClassAndStructors(io_github_mrrfv_RyzenHVUserClient, IOUserClient)

bool io_github_mrrfv_RyzenHVUserClient::initWithTask(task_t owningTask, void *securityToken,
                                                     UInt32 type)
{
    if (!super::initWithTask(owningTask, securityToken, type))
        return false;

    fOwner   = nullptr;
    fIsAdmin = clientHasPrivilege(securityToken, kIOClientPrivilegeAdministrator) ==
               kIOReturnSuccess;
    /*
     * Boot-arg rhv_allow_users=1 lets the local console user do what root can with the diagnostics
     * that change state (log level, selftest, hv state). It grants no access to guests.
     */
    if (!fIsAdmin) {
        uint32_t allowUsers = 0;
        if (PE_parse_boot_argn("rhv_allow_users", &allowUsers, sizeof(allowUsers)) && allowUsers)
            fIsAdmin = clientHasPrivilege(securityToken, kIOClientPrivilegeLocalUser) == kIOReturnSuccess;
    }
    /*
     * Read-only methods (info, log, stats) are open to everyone. Methods that
     * change state (fIsAdmin) need root.
     */
    return true;
}

bool io_github_mrrfv_RyzenHVUserClient::start(IOService *provider)
{
    if (!super::start(provider))
        return false;
    fOwner = OSDynamicCast(io_github_mrrfv_RyzenHV, provider);
    if (!fOwner)
        return false;

    RHV_DBG("user client opened (admin=%d)", fIsAdmin);
    return true;
}

IOReturn io_github_mrrfv_RyzenHVUserClient::clientClose()
{
    RHV_DBG("user client closed");
    if (!isInactive())
        terminate();
    return kIOReturnSuccess;
}

IOReturn io_github_mrrfv_RyzenHVUserClient::externalMethod(uint32_t selector,
                                                           IOExternalMethodArguments *arguments,
                                                           IOExternalMethodDispatch *dispatch,
                                                           OSObject *target, void *reference)
{
    typedef io_github_mrrfv_RyzenHVUserClient C;

    static const IOExternalMethodDispatch kMethods[kRHVMethodCount] = {
        /* kRHVMethodGetInfo */
        { (IOExternalMethodAction)&C::sGetInfo, 0, 0, 0, sizeof(RHVInfo) },
        /* kRHVMethodReadLog: 1 scalar in (cursor), struct out */
        { (IOExternalMethodAction)&C::sReadLog, 1, 0, 0, sizeof(RHVLogChunk) },
        /* kRHVMethodSetLogLevel: 1 scalar in (level) */
        { (IOExternalMethodAction)&C::sSetLogLevel, 1, 0, 0, 0 },
        /* kRHVMethodGetStats */
        { (IOExternalMethodAction)&C::sGetStats, 0, 0, 0, sizeof(RHVStats) },
        /* kRHVMethodSelfTest: 2 scalars out (ok, total) */
        { (IOExternalMethodAction)&C::sSelfTest, 0, 0, 2, 0 },
        /* kRHVMethodHvControl: 2 scalars in (cmd, value), 2 scalars out (state bits, CPUs turned on) */
        { (IOExternalMethodAction)&C::sHvControl, 2, 0, 2, 0 },
    };

    static_assert(sizeof(kMethods) / sizeof(kMethods[0]) == kRHVMethodCount,
                  "one dispatch entry per selector");

    if (selector >= kRHVMethodCount) {
        RHV_WARN("user client: unknown selector %u", selector);
        return kIOReturnUnsupported;
    }


    dispatch = const_cast<IOExternalMethodDispatch *>(&kMethods[selector]);
    target   = this;
    return super::externalMethod(selector, arguments, dispatch, target, reference);
}

/* Common prologue of the methods below. */
#define RHV_ME()                                                                         \
    auto *me = OSDynamicCast(io_github_mrrfv_RyzenHVUserClient, target);                 \
    if (!me || !me->fOwner)                                                              \
        return kIOReturnNotAttached

#define RHV_ADMIN()                                                                      \
    if (!me->fIsAdmin)                                                                   \
        return kIOReturnNotPrivileged

IOReturn io_github_mrrfv_RyzenHVUserClient::sGetInfo(OSObject *target, void *,
                                                     IOExternalMethodArguments *args)
{
    RHV_ME();
    RHVInfo info;
    me->fOwner->getInfo(&info);
    bcopy(&info, args->structureOutput, sizeof(info));
    return kIOReturnSuccess;
}

IOReturn io_github_mrrfv_RyzenHVUserClient::sReadLog(OSObject *target, void *,
                                                     IOExternalMethodArguments *args)
{
    RHV_ME();
    /* Fill IOKit's own output buffer directly, 4 KiB is too much for the kernel stack. */
    rhv::log::read(args->scalarInput[0], (RHVLogChunk *)args->structureOutput);
    return kIOReturnSuccess;
}

IOReturn io_github_mrrfv_RyzenHVUserClient::sSetLogLevel(OSObject *target, void *,
                                                         IOExternalMethodArguments *args)
{
    RHV_ME();
    RHV_ADMIN();
    if (args->scalarInput[0] > RHV_LOG_TRACE)
        return kIOReturnBadArgument;

    rhv::log::setLevel((uint32_t)args->scalarInput[0]);
    RHV_SYNC("log level set to %u by user client", (uint32_t)args->scalarInput[0]);
    return kIOReturnSuccess;
}

/* Current state bits of the front end, for the HvControl answer. */
static uint64_t hvStateBits()
{
    return (rhv::hv::registered() ? kRHVHvStateRegistered : 0) |
           (rhv::hv::tprShadow() ? kRHVHvStateTpr : 0);
}

/*
 * kRHVMethodHvControl. Reads (kRHVHvGet) are open to everyone; every other command changes state and needs admin.
 * Answers scalar[0] = state bits, scalar[1] = the CPUs kRHVHvSvmRescan turned on (0 otherwise).
 */
IOReturn io_github_mrrfv_RyzenHVUserClient::sHvControl(OSObject *target, void *,
                                                       IOExternalMethodArguments *args)
{
    RHV_ME();
    uint32_t cmd = (uint32_t)args->scalarInput[0], value = (uint32_t)args->scalarInput[1];
    if (cmd != kRHVHvGet) {
        RHV_ADMIN();
    }

    uint64_t enabled = 0;
    switch (cmd) {
    case kRHVHvGet:
        break;
    case kRHVHvTpr:
        if (!rhv::hv::setTprShadow(value != 0))
            return kIOReturnNotReady;
        break;
    case kRHVHvSvmRescan:
        enabled = rhv::svm::rescan();       /* CPUs that came online after the kext started */
        break;
    default:
        return kIOReturnBadArgument;
    }

    args->scalarOutput[0] = hvStateBits();
    args->scalarOutput[1] = enabled;
    return kIOReturnSuccess;
}

IOReturn io_github_mrrfv_RyzenHVUserClient::sGetStats(OSObject *target, void *,
                                                      IOExternalMethodArguments *args)
{
    RHV_ME();
    RHVStats stats;
    me->fOwner->getStats(&stats);
    bcopy(&stats, args->structureOutput, sizeof(stats));
    return kIOReturnSuccess;
}

IOReturn io_github_mrrfv_RyzenHVUserClient::sSelfTest(OSObject *target, void *,
                                                      IOExternalMethodArguments *args)
{
    RHV_ME();
    RHV_ADMIN();
    uint32_t ok = 0, total = 0;
    me->fOwner->runSelfTest(&ok, &total);
    args->scalarOutput[0] = ok;
    args->scalarOutput[1] = total;
    return kIOReturnSuccess;
}
