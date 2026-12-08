import React from 'react';
import { Wifi124Regular, Globe24Regular, Link24Regular, Info20Regular } from '@fluentui/react-icons';

export function ConnectionPathLabel({ path }) {
  const Icon = path.kind === 'lan' ? Wifi124Regular : path.kind === 'internet' || path.kind === 'internet-relay' ? Globe24Regular : path.kind === 'relay' ? Link24Regular : Info20Regular;
  return <span className={`connection-path-label ${path.kind}`} aria-label={`连接路径：${path.label}`}><Icon aria-hidden="true" /><span>{path.label}</span></span>;
}
