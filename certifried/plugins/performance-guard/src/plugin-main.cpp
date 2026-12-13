// CertiFried performance guard: module entry. Task 3.1 ships only the core library (src/core); 3.2 adds the probes and
// 3.3 the monitor, the dock and the proc handler, all started from obs_module_load below.

#include <obs-module.h>

OBS_DECLARE_MODULE()

MODULE_EXPORT const char *obs_module_name(void)
{
	return "CertiFried Performance Guard";
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Recommends stream settings for this PC and watches for performance problems.";
}

bool obs_module_load(void)
{
	return true;
}
