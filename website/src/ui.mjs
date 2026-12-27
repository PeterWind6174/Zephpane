const repo='https://github.com/PeterWind6174/Zephpane';
export const version='v0.1.0';
const downloads=repo+'/releases/download/'+version+'/';
export const packages={
  mac:downloads+'Zephpane-phase1-2f233acc94d1-mac-arm64.dmg',
  win:downloads+'ZephpaneSetup-phase1-2f233acc94d1.exe',
  linux:downloads+'zephpane-server-0.1.0-x86_64-unknown-linux-musl.tar.gz',
  checksums:downloads+'SHA256SUMS'
};
export const links={repo,host:repo+'/blob/main/server/deploy/README.md',license:repo+'/blob/main/LICENSE',
  build:repo+'/blob/main/BUILD.md',issues:repo+'/issues',release:repo+'/releases/tag/'+version};
const paths={
  globe:'M21 12a9 9 0 1 1-18 0 9 9 0 1 1 18 0 M3 12h18 M12 3C6.5 7 6.5 17 12 21C17.5 17 17.5 7 12 3Z',
  theme:'M21 12a9 9 0 1 1-18 0 9 9 0 1 1 18 0 M12 3V21A9 9 0 0 1 12 3Z',
  git:'M8 21v-3.4c-3 .8-3.5-1.3-4-1.8l-1-.8m13 6v-3.5c0-1.1-.4-1.6-1-2 3.5-.4 6-1.8 6-6.1 0-1.4-.6-2.6-1.5-3.4.2-.9.3-2-.2-3.4-1.9 0-3.2.8-4.2 1.4a15 15 0 0 0-6.2 0C7.6 3.1 6.4 2.6 4.7 2.6c-.5 1.4-.4 2.5-.2 3.4C3.6 6.8 3 8 3 9.4c0 4.3 2.5 5.7 6 6.1-.6.4-1 1-1 2',
  download:'M12 2v13m-5-5 5 5 5-5M4 17v3h16v-3',
  panes:'M4 3h11v10H2V5a2 2 0 0 1 2-2Zm11 6h7v12H9v-8m-7-6h13',
  dock:'M3 5h18v11H3zM5 20h14M8 12h.1M12 12h.1M16 12h.1',
  launch:'M14 3h7v7m0-7-11 11m0-9H4v15h15v-6',
  clipboard:'M9 4H5v17h14V4h-4M9 2h6v5H9zM9 12h6m-6 4h4',
  drag:'M12 9V2m-3 3 3-3 3 3m-3 10v7m-3-3 3 3 3-3M9 12H2m3 3-3-3 3-3m10 3h7m-3-3 3 3-3 3',
  full:'M3 9V3h6m6 0h6v6m0 6v6h-6m-6 0H3v-6M8 9h8v6H8z',
  arrow:'M3 12h18m-6-6 6 6-6 6',
  monitor:'M2 4h20v13H2zM8 21h8m-4-4v4',
  close:'M5 5l14 14M19 5 5 19',
  play:'M6 3v18l14-9z',pause:'M8 4v16m8-16v16',
  sound:'M4 9h4l5-5v16l-5-5H4zM16 8q4 4 0 8m3-11q6 7 0 14',
  keyboard:'M2 5h20v14H2zM6 9h.3m3.7 0h.3m3.7 0h.3m3.7 0h.3M6 12h.3m3.7 0h.3m3.7 0h.3m3.7 0h.3M8 15h8',
  shield:'M12 2 3 6v5q0 6 9 11 9-5 9-11V6ZM8 12l3 3 5-6',
  zoom:'M17 10a7 7 0 1 1-14 0 7 7 0 1 1 14 0M15 15l6 6M7 10h6m-3-3v6',
  connect:'M2 5h8v6H2zM14 13h8v6h-8zM6 11v5h5m7-3V8h-5',
  file:'M5 2h9l5 5v15H5ZM14 2v6h5M9 12h6m-6 4h6',
  back:'M21 12H3m6-6-6 6 6 6',
  check:'M4 12l5 5L20 6',
};
export const icons=name=>`<svg viewBox="0 0 24 24" width="22" height="22" aria-hidden="true" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round" fill="${name==='theme'?'currentColor':'none'}" fill-rule="evenodd"><path d="${paths[name]}"/></svg>`;
export const app=(id,alt='')=>`<img alt="${alt}" src="/media/${id}.svg">`;
export const dots='<i class="traffic"><i></i><i></i><i></i></i>';
export const platforms=[['mac','macOS'],['win','Windows'],['linux','Linux']];
export function tabs(id,title,items,active=0){
  return `<div class="tabs" data-tabs="${id}" role="group" aria-label="${title}">${items.map((label,i)=>`<button type="button" aria-pressed="${i===active}">${label}</button>`).join('')}</div>`;
}
export const button=(text,url,icon='arrow',secondary=false)=>`<a class="btn${secondary?' alt':''}" href="${url}">${icons(icon)}${text}</a>`;
export function matrix(t,href){
  const head=t('我正在用','From'), to=t('我要连接','Connect to');
  const value=(i,j)=>i===0&&j===1?t('已发布','Available'):t('规划中','Planned');
  return `<div class="matrix card" id="directions">
    <table><thead><tr><th>${head} ↓　${to} →</th>${platforms.map(([,os])=>`<th>${os}</th>`).join('')}</tr></thead>
    <tbody>${platforms.map(([,label],i)=>`<tr><th scope="row">${label}</th>${platforms.map(([,os],j)=>`<td>
      <button aria-label="${label} → ${os} · ${value(i,j)}" data-pair="${i}${j}" aria-pressed="${i===0&&j===1}">${value(i,j)}</button></td>`).join('')}</tr>`).join('')}</tbody></table>
    <div class="pickers">${[head,to].map((name,i)=>`<label>${name}<select>${platforms.map(([,label],j)=>`<option ${i===j?'selected':''}>${label}</option>`).join('')}</select></label>`).join('')}</div>
    <div class="pair-detail" aria-live="polite"><strong>macOS → Windows</strong>
      <p>${t('Apple 芯片 Mac 控制 Windows 11 x64。支持整屏、窗口融合、文件传输与远端声音。高清融合需启用兼容的虚拟副屏。','Control Windows 11 x64 from an Apple silicon Mac with full desktop, window fusion, file transfers and audio. HD fusion requires a compatible virtual secondary display.')}</p>
      <p hidden>${t('完整版规划方向。整屏、融合、文件与声音待两端验证，当前未提供此方向的安装组合。','Planned for the complete product. Desktop, fusion, file and audio support await testing on both ends. No installation pair is available yet.')}</p>
      <a class="link" href="${href('download')}">${t('查看获取方式','See availability')} ↗</a></div></div>`;
}
