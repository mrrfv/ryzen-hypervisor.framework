#ifndef RYZENHV_USERCLIENT_HPP
#define RYZENHV_USERCLIENT_HPP

#include <IOKit/IOUserClient.h>

class io_github_mrrfv_RyzenHV;

/*
 * One instance per IOServiceOpen() from userland (rhv-info, ...). Diagnostics only: no VM is created or run through
 * this class. VMs come in through the hv_set_traps front end (HvFrontend.cpp), the only place access is decided.
 */
class io_github_mrrfv_RyzenHVUserClient : public IOUserClient {
    OSDeclareDefaultStructors(io_github_mrrfv_RyzenHVUserClient)

public:
    bool initWithTask(task_t owningTask, void *securityToken, UInt32 type) override;
    bool start(IOService *provider) override;
    IOReturn clientClose() override;
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *arguments,
                            IOExternalMethodDispatch *dispatch, OSObject *target,
                            void *reference) override;

private:
    static IOReturn sGetInfo(OSObject *target, void *reference, IOExternalMethodArguments *args);
    static IOReturn sReadLog(OSObject *target, void *reference, IOExternalMethodArguments *args);
    static IOReturn sSetLogLevel(OSObject *target, void *reference,
                                 IOExternalMethodArguments *args);
    static IOReturn sGetStats(OSObject *target, void *reference, IOExternalMethodArguments *args);
    static IOReturn sSelfTest(OSObject *target, void *reference, IOExternalMethodArguments *args);
    static IOReturn sHvControl(OSObject *target, void *reference, IOExternalMethodArguments *args);

    io_github_mrrfv_RyzenHV *fOwner;
    bool                     fIsAdmin;
};

#endif /* RYZENHV_USERCLIENT_HPP */
