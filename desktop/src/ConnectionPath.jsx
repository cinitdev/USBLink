import { Wifi120Regular, Globe20Regular } from '@fluentui/react-icons';
import { connectionPath } from './connection-path.mjs';
export function ConnectionPath({peer}) {
  const path=connectionPath(peer);
  const Icon=path.local?Wifi120Regular:Globe20Regular;
  return <span className={`cx-connection-path ${path.local?'local':''}`}><Icon aria-hidden="true"/>{path.label}{peer?.sharingInfo?.sharingMode==='lan'&&<span className="cx-mode-label">仅局域网</span>}</span>;
}
