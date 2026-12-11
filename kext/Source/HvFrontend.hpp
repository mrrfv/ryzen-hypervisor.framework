/*
 * HvFrontend.hpp - the kext registers itself with xnu as the hypervisor provider, in the place of Apple's AppleHV, so that the
 * unmodified Hypervisor.framework talks to this kext directly (no shim, no injected library, no patched application). See docs/NATIVE.md.
 *
 * Defaults, with no boot-args at all (installing the kext is the opt-in):
 *   rhv_hv=0           keep the front end out: nothing is registered
 *   rhv_tpr_shadow=0   do not offer the TPR shadow to the VMs created afterwards (the default offers it to every client)
 *   rhv_entitlement=N  0: no entitlement check; 1: log which entitlement the calling task holds (default); 2: refuse tasks that have
 *                      neither com.apple.security.hypervisor nor the legacy com.apple.vm.hypervisor (HV_DENIED)
 *
 * Without the registration nothing here runs. Unimplemented traps are logged and answer HV_UNSUPPORTED.
 */
#ifndef RYZENHV_HVFRONTEND_HPP
#define RYZENHV_HVFRONTEND_HPP

class io_github_mrrfv_RyzenHV;

namespace rhv {
namespace hv {

/* Start-up: registers unless rhv_hv=0, then writes kern.hv_support. */
void start(io_github_mrrfv_RyzenHV *service);
/* Undoes everything (kext stop). */
void stop();

/* Run-time control, used by the user client (rhv-info hv ...). */
bool setTprShadow(bool on);      /* offer the TPR shadow to VMs created afterwards */
bool tprShadow();
bool registered();               /* true while registered as the hv_set_traps front end */

} // namespace hv
} // namespace rhv

#endif
