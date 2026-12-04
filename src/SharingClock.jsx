import { useEffect, useState } from 'react';
import { sharingTime } from './sharing-clock.mjs';
export function SharingClock({ peer }) {
  const [now, setNow] = useState(Date.now());
  useEffect(() => {
    let timer;
    const update = () => { clearInterval(timer); setNow(Date.now()); if (!document.hidden) timer = setInterval(() => setNow(Date.now()), 1000); };
    update(); document.addEventListener('visibilitychange', update);
    return () => { clearInterval(timer); document.removeEventListener('visibilitychange', update); };
  }, []);
  const text = sharingTime(peer?.sharingInfo, now, peer?.online);
  return text ? <small className="sharing-clock">{text}</small> : null;
}
