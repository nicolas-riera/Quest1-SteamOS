# Touch Pro controllers ("Starlet") on a Quest 1 (issue #79)

## 2026-12-25: a study from the controller's own system update. A wall: the pairing

**Verdict: not doable with a retail controller.** Before a Touch Pro accepts a headset, it checks that the headset
proves its identity with a certificate chain issued by Meta and a signature made by the matching key. A Quest 1 running
SteamOS has neither to offer, and getting or imitating one is out of this project's bounds. Nothing was tried on a
headset, and nothing is worth trying.

Marks: [R] read in a binary or in decompiled code, [M] measured or published by others, [G] guess. Source: the Touch
Pro's own full system update (Android 14, build 51646250035700400, built 2026-09-24), a third party's download with a
third party's analysis notes, kept outside the repository. The points below that decide the verdict were read again in
the decompiled `CMSController` app and device certificate library, not taken from the notes. The image's signature
was not checked by us. Nothing of it is in the repository.

### What the controller is

* A computer of its own: Qualcomm "bengal" (8 cores, about 1 GB of RAM), screenless Android 14, two microcontrollers
  (an nRF52832 for the IMU, haptics, cameras and radio; a second one for buttons, stick, touch and stylus) and three
  cameras [R, notes].
* It tracks itself: visual-inertial SLAM on its own processor and DSP, with its own maps [R, notes]. So a headset would
  not need to see it, but would need to share a frame of reference with it.

### 1. How it joins a headset

* **Radios.** Bluetooth is not built into its kernel (`CONFIG_BT` is not set) [R], so there is no Bluetooth LE first
  contact. The first contact and the control channel are Meta's 2.4 GHz radio ("Pulsar"), the one SyncBoss speaks,
  carrying protobuf messages [R].
* **Pairing, over that radio.** The headset sends its certificate chain, a key exchange and a challenge, signed. The
  controller verifies the chain against Meta's attestation roots and the signature, then answers with its own. The
  headset's second message, encrypted, returns the controller's challenge, signed again, with the radio's network id and
  key. Only then does the controller store them [R, `SecurePairingUtils`].
* **The check is not optional on a retail unit.** The controller skips it only when it has no trustworthy identity of
  its own, is unlocked or a development build, or belongs to Meta's staff [R, `PermissivePairingUtils`]. A controller
  bought in a shop is none of these [G, by definition].
* **What the headset would need**: an attested device identity whose private key sits in a Meta headset's TrustZone.
  That is a key and a certificate of Meta's. **The wall.** We did not look into whether a Quest 1 holds one, or how
  Android would reach it, and will not.
* Below that, the radio's own pairing is a second, unsettled hurdle: the Quest 1's SyncBoss only offers the older
  pairing without ECDH (controllers-native.md section 10). Whether the Touch Pro's radio takes it was not established
  [G]. It does not change the verdict.
* **Meta's cloud** registers the controller's identity and signs its updates [R, notes]; the pairing exchange itself is
  checked locally against roots built into the app [R].
* Officially the Touch Pro pairs with Quest Pro, Quest 2 (from system v47) and Quest 3, not Quest 1
  [M: [Meta's help page](https://www.meta.com/help/quest/667591367977925/),
  [UploadVR](https://www.uploadvr.com/quest-pro-controllers-quest-2/), read as search summaries].

### 2 to 4. Past the wall (seen in passing, not studied)

* **The link carries** control messages, state, battery and time synchronisation over the radio; Wi-Fi carries the bulk
  data. The headset sends a network name, password, frequency and ports, and the controller joins that Wi-Fi Direct
  group (or an ordinary network) as a client [R, `P2pConnectInfo`, `WifiDirect`]. The tracking map is shared over TLS
  with certificates exchanged at pairing [R]. So the headset would be the access point, on a second channel beside a
  Steam Link VR stream. The controller's sensor library names a pose integration on its radio microcontroller [R, names
  only]; how the pose reaches the headset was not traced.
* **The Quest 1** has no Starlet in its `libsyncboss` (LCON only) [R, controllers-native.md]. Its tracking engine's
  model table does name Starlet (7001, section 10 there) [R], which is the LED model for the headset's cameras and not
  this controller's self-tracking. Its Wi-Fi's ability to run that group beside a stream was not studied.
* **SteamVR** and Steam Link VR: not studied.

### Ways, ranked

1. **None for a retail Touch Pro** with the controller's and SyncBoss's software left as they are.
2. A development or unlocked controller would skip the check. Users do not have one, and unlocking or changing a
   controller's software is excluded here.
3. For better controllers on a Quest 1, the paths already open are the Quest 2's
   ([controllers-native.md](controllers-native.md) section 9) and the WMR ones.

### What would reopen it

A Meta update to the controller that accepts an unattested headset, or a published, authorised way to pair it with other
hosts. No test plan: every step past reading takes the controller from the headset that owns it and cannot reach a
working pairing.
