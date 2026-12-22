// Quest 1 hardware video: YouTube takes the codecs this browser decodes in hardware.
//
// The headset decodes H.264 and, since 2026-12-22, VP9 on its video decoder (src/vaapi/quest1_drv_video.c), AV1 only
// in software.
// YouTube picks AV1 or VP9 whenever the browser calls them smooth, which Chromium does for software decoders until
// its own statistics say otherwise: 1080p60 in AV1 then drops half its frames (2026-12-05: 54 % dropped, H.264 3 %).
// So on YouTube's pages a codec the browser would decode in software is reported as unsupported to the page; the
// hardware's are untouched. What the hardware decodes is asked of the browser itself (Media Capabilities,
// powerEfficient), so a codec that gets a hardware decoder later is offered again without a change here. VP9 is the
// exception: decoded in hardware, it still drops more frames than H.264 on YouTube's page with the panels on (2026-12-22:
// 25-50 % against 12-39 % at 1080p60, docs/desktop.md), so YouTube stays on H.264 until that is solved.
(() => {
  const softwareOnly = new Set(['vp8', 'vp9', 'av1']); // until the browser says otherwise
  const family = (type) => {
    const t = String(type).toLowerCase();
    if (/av01/.test(t)) return 'av1';
    if (/vp0?9/.test(t)) return 'vp9';
    if (/vp8/.test(t)) return 'vp8';
    return null;
  };
  const refused = (type) => softwareOnly.has(family(type));

  const caps = navigator.mediaCapabilities;
  const decodingInfo = caps && caps.decodingInfo ? caps.decodingInfo.bind(caps) : null;
  if (decodingInfo) {
    const probes = {
      av1: 'video/mp4; codecs="av01.0.09M.08"',
    };
    for (const [name, contentType] of Object.entries(probes)) {
      decodingInfo({type: 'media-source', video: {contentType, width: 1920, height: 1080, bitrate: 8e6, framerate: 60}})
          .then((r) => { if (r && r.supported && r.powerEfficient) softwareOnly.delete(name); })
          .catch(() => {});
    }
    caps.decodingInfo = function (config) {
      const v = config && config.video;
      if (v && refused(v.contentType))
        return Promise.resolve({supported: false, smooth: false, powerEfficient: false});
      return decodingInfo(config);
    };
  }

  for (const MS of [window.MediaSource, window.ManagedMediaSource]) {
    if (!MS || !MS.isTypeSupported) continue;
    const isTypeSupported = MS.isTypeSupported.bind(MS);
    MS.isTypeSupported = (type) => !refused(type) && isTypeSupported(type);
  }

  const canPlayType = HTMLMediaElement.prototype.canPlayType;
  HTMLMediaElement.prototype.canPlayType = function (type) {
    return refused(type) ? '' : canPlayType.call(this, type);
  };
})();
