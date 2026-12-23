#!/bin/sh
# micprobe.sh QUANTUM [SECONDS] (as root on the headset): times the microphone's filters with micprobe.c, on copies of them
# in a PipeWire client of its own (other node names; the live ones are not touched), at a quantum of QUANTUM samples.
# micprobe is built in $MICPROBE_DIR (/home/steamos/q1mic); DN: another build of the fan's filter; LS=1: the links.
Q=${1:-960} S=${2:-8} D=${MICPROBE_DIR:-/home/steamos/q1mic}
NL=$Q
cat > $D/test.conf <<EOF
context.properties = { log.level = 2 core.daemon = false }
context.spa-libs = { audio.convert.* = audioconvert/libspa-audioconvert support.* = support/libspa-support }
context.modules = [
  { name = libpipewire-module-rt args = { nice.level = -11 rt.prio = 60 } flags = [ ifexists nofail ] }
  { name = libpipewire-module-protocol-native }
  { name = libpipewire-module-client-node }
  { name = libpipewire-module-adapter }
  { name = libpipewire-module-echo-cancel args = {
      library.name = aec/libspa-aec-webrtc monitor.mode = true node.latency = $NL/48000
      capture.props = { node.name = "t-aec-capture" node.autoconnect = false audio.channels = 1 audio.position = [ MONO ] }
      sink.props = { node.name = "t-aec-sink" node.autoconnect = false }
      source.props = { node.name = "t-aec" media.class = Audio/Source priority.session = 1 audio.channels = 1 audio.position = [ MONO ] }
      aec.args = { webrtc.gain_control = false webrtc.noise_suppression = false webrtc.transient_suppression = false } } }
  { name = libpipewire-module-filter-chain args = {
      filter.graph = { nodes = [ { type = ladspa name = denoise plugin = ${DN:-/usr/local/lib/ladspa/quest1_denoise.so} label = quest1_denoise control = { "reduction" = 18 } } ] }
      audio.rate = 48000 audio.channels = 1 audio.position = [ MONO ]
      capture.props = { node.name = "t-dn-capture" node.autoconnect = false node.latency = $NL/48000 }
      playback.props = { node.name = "t-clean" media.class = Audio/Source priority.session = 1 node.latency = $NL/48000 } } }
]
EOF
chown -R steamos: $D
U="runuser -u steamos -- env XDG_RUNTIME_DIR=/run/user/1000"
$U pipewire -c $D/test.conf & P=$!
sleep 1.5
$U $D/micprobe $S $Q & M=$!
sleep 1
L="$U pw-link"
$L micprobe:out micprobe:ref
$L micprobe:out t-aec-capture:input_MONO
$L t-aec:capture_MONO micprobe:a
$L t-aec:capture_MONO t-dn-capture:input_MONO
$L t-clean:capture_MONO micprobe:b
[ -n "$LS" ] && { $L -iol | grep -A3 -E 't-|micprobe'; $U pw-top -b -n 2 | grep -E 'QUANT|t-|micprobe|quest1' | tail -12; }
wait $M
kill $P
