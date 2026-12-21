// quest1_pmclient.c: Meta's cnss-daemon (the Wi-Fi firmware's helper) asks Android's peripheral manager to keep the modem
// up (pm_client_register, libperipheral_client.so). That service does not run here: holo-android-modem.sh holds the
// modem itself, and pm-service could also stop it, which hangs the SoC. libbinder looks for a missing vendor service for
// 5 s before pm_client_register gives up, and only then does cnss-daemon send the firmware its board data: wlan0 came 5 s
// late at each boot (2026-12-21: started at 10.6 s, "Failed to register pm client, ret = -1" at 15.65), and Steam, whose
// start ends with its login, waited for the network. Preloaded into cnss-daemon, this gives the same answer at once.
//
// A bionic library without any dependency: gcc -shared -nostdlib (tools/build-native.sh).

__attribute__((visibility("default"))) int pm_client_register(void *cb, void *data, const char *dev, const char *name,
                                                              int *state, void **handle);

int pm_client_register(void *cb, void *data, const char *dev, const char *name, int *state, void **handle)
{
	(void)cb, (void)data, (void)dev, (void)name, (void)state, (void)handle;
	return -1; // the real one's answer (it leaves *handle alone too)
}
