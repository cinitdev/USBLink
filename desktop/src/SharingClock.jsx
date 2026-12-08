import { useEffect, useState } from 'react';
import { Timer16Regular } from '@fluentui/react-icons';
import { sharingTime } from './sharing-clock.mjs';
export function SharingClock({ peer }) {
  const [, refreshClock] = useState(0);
  const timed = !!peer?.sharingInfo && peer.sharingInfo.remainingMs >= 0 && peer.sharingInfo.limitMinutes !== 0;
  useEffect(() => {
    if (!timed) return;
    let timer;
    const tick = () => refreshClock(value => value + 1);
    const update = () => { clearInterval(timer); tick(); if (!document.hidden) timer = setInterval(tick, 1000); };
    update(); document.addEventListener('visibilitychange', update);
    return () => { clearInterval(timer); document.removeEventListener('visibilitychange', update); };
  }, [timed]);
  // A newly sampled peer can be newer than the last timer tick. Use render
  // time so background status updates do not briefly show a stale clock.
  const clock = sharingTime(peer?.sharingInfo, Date.now(), peer?.online);
  if (!clock) return null;
  if (clock.state !== 'active') return <span className="sharing-clock-note"><Timer16Regular aria-hidden="true" />{clock.label}</span>;
  return <span className="sharing-clock" aria-label={`限时共享，剩余 ${clock.remaining}，已共享 ${clock.elapsed}`}>
    <span className="sharing-clock-remaining"><Timer16Regular aria-hidden="true" /><span>剩余</span><b>{clock.remaining}</b></span>
    <span className="sharing-clock-elapsed">已共享 <b>{clock.elapsed}</b></span>
  </span>;
}
