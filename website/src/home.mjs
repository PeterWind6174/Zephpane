import {links,icons,app,dots,tabs,button,matrix,platforms} from './ui.mjs';

const phrase=text=>text.split('|').map(part=>`<span>${part}</span>`).join('');
const heading=(title,desc)=>`<div class="heading reveal"><h2>${phrase(title)}</h2><p>${desc}</p></div>`;
const section=(id,title,desc,demo,layout='')=>`<section class="section wrap ${layout}" id="${id}">${heading(title,desc)}<div class="reveal visual">${demo}</div></section>`;
const features=items=>`<div class="features">${items.map(([icon,title,text])=>`<div class="reveal">${icons(icon)}<h3>${title}</h3><p>${text}</p></div>`).join('')}</div>`;

export function renderHome({t,en,href}) {
  const file=t('项目笔记.txt','Project notes.txt');
  const computer=t('书房工作站','Study PC');
  const apps={finder:t('访达','Finder'),explorer:t('文件资源管理器','File Explorer'),note:t('记事本','Notepad')};
  const taskbar=`<div class="taskbar">${['windows','explorer','note','browser','calc','code'].map(x=>app(x)).join('')}<small>09:41</small></div>`;
  const note=`<div class="windows-title">${app('note')}${file}<span>─　□　×</span></div>
    <div class="note-menu">${t('文件　编辑　查看','File　Edit　View')}</div><div class="note-copy">${t('本周安排','This week')}<br><br>${t('整理设计文稿','Organize design files')}<br>${t('确认演示时间','Confirm the demo time')}<br>${t('准备周五的分享','Prepare for Friday')}<i></i></div>`;
  const hero=`<section class="hero" id="intro">
    <script>if(!matchMedia('(prefers-reduced-motion: reduce)').matches)document.currentScript.parentElement.classList.add('live')</script>
    <div class="stage">
      <div class="pitch wrap"><h1>${phrase(t('两台电脑，|同一个桌面。','Two computers,|one desktop.'))}</h1>
      <p>${t('用 Zephpane 打开另一台电脑上的应用，和本机窗口并排使用。需要时，随时切回完整的远程桌面。','Open apps from another computer alongside your own. Switch to the full remote desktop whenever you need it.')}</p></div>
      <canvas aria-hidden="true"></canvas>
      <div class="hero-window" aria-hidden="true"><div class="framebar">${dots}Windows 11 · ${computer}</div>
        <div class="note-window">${note}</div>${taskbar}</div>
      <h2 class="caption">${t('窗口在眼前，电脑在书房。','The window is here. The PC is in your study.')}</h2>
    </div></section>`;
  const devices=section('devices',t('你的每台电脑，|都在这里。','All your computers,|in one place.'),
    t('用 Mac 连到书房的 Windows，回到书房也能从 Windows 连回 Mac。macOS、Windows 和 Linux 都能发起和接受连接。','Connect to your Windows PC from a Mac, then go the other way. The full product brings both roles to macOS, Windows and Linux.'),
    `<div class="pile">${[platforms[0],platforms[2],platforms[1]].map(([os,label],i)=>`<button class="device" style="--rank:${i}" aria-pressed="${i===0}" aria-label="${label}"><span>${label}</span><img src="/media/${os}.webp" alt="Zephpane · ${label}" width="2240" height="1616" loading="lazy"></button>`).join('')}</div>
    <p class="fine center">${t('完整版演示','Full product preview')} · <a class="link" href="${href('compatibility')}">${t('当前支持范围','Current support')} ↗</a></p>`,'split');
  const desktop=section('fusion',t('只留下|正在用的窗口。','Just the windows|you need.'),
    t('记事本在 Windows 上运行。把它放在访达旁边，点 Dock 里的图标就能叫回来。','Notepad runs on Windows. Place it next to Finder and bring it back with a click in the Dock.'),
    `<div class="desk" data-focused="note">
      <div class="menubar">${app('zephpane')}<b>Zephpane</b>　${t('显示　窗口','View　Window')}<time>9:41</time></div>
      <div class="remote"><div class="framebar">${dots}Windows 11</div>${taskbar}</div>
      <div class="finder floating"><div class="framebar">${dots}${t('文稿','Documents')}</div><div class="folders">${[t('工作','Work'),t('会议','Meetings'),t('图片','Images')].map(f=>`<div><i></i>${f}</div>`).join('')}</div></div>
      <div class="explorer floating"><div class="windows-title">${app('explorer')}${t('文档','Documents')}<span>─　□　×</span></div>
      <div class="address">←　→　↑　　${t('此电脑　〉 文档','This PC　〉 Documents')}</div>${[t('项目资料','Project'),t('会议记录','Minutes'),t('设计文稿','Design')].map(x=>`<div class="folderline">${app('explorer')} ${x}</div>`).join('')}</div>
      <div class="note-window floating">${note}</div>
      <div class="tray"><b>${app('zephpane')} Zephpane</b><span>${computer}</span><small>●　${t('局域网直连','Direct · LAN')}</small></div>
      <div class="dock">${Object.entries(apps).map(([k,label])=>`<button data-focus="${k}" title="${label}" aria-label="${label}" aria-pressed="${k==='note'}">${app(k)}</button>`).join('')}</div>
    </div>
    <div class="deskbar">${tabs('view',t('视图','View'),[t('整屏','Desktop'),t('融合','Fusion')])}
      <button class="auto" aria-label="${t('自动切换','Auto switch')}" aria-pressed="true">${icons('pause')}${icons('play')}</button>
      <small>${t('试试切换视图，或点一下 Dock 里的应用。','Switch views or choose an app in the Dock.')}</small></div>
    ${features([
      ['panes',t('独立窗口','Individual windows'),t('把记事本挪到访达旁边。','Move Notepad next to Finder.')],
      ['dock',t('Dock 切换','Dock switching'),t('点哪个应用，就唤回哪个。','Bring just one app to the front.')],
      ['launch',t('远程启动','Launch apps'),t('按 ⌥ Space 打开 Windows 开始菜单。','Press ⌥ Space for Windows Start.')],
      ['clipboard',t('剪贴板','Clipboard'),t('这边复制，换到另一边粘贴。','Copy here, paste there.')],
      ['drag',t('双向拖放','Drag and drop'),t('把文件拖进目标文件夹。','Drag files between the two computers.')],
      ['full',t('整屏与融合','Desktop and fusion'),t('切回整屏，笔记仍停在刚才那一行。','Switch back without losing your place.')]
    ])}`);
  const displays=section('displays',t('两块屏幕，|一起看。','Two screens,|side by side.'),
    t('先看完整的远程桌面，再选一块屏幕看细节。文字偏小，可以放大画面，或在兼容的虚拟副屏上启用高清融合。','See both screens, then focus on either one. Zoom in or use HD fusion with a compatible virtual display.'),
    `<div class="monitors" data-screen="0"><div>${app('explorer')}${t('项目资料','Project')}</div><div><div class="note-window">${note}</div></div></div>
      ${tabs('screens',t('选择屏幕','Select display'),[t('双屏','Both'),t('主屏','Main'),t('副屏','Second')])}`,'split');
  const doc=section('documents',t('从访达打开，|在另一端编辑。','Open here.|Edit there.'),
    t('选中「项目笔记.txt」，交给书房的 Windows 记事本。编辑完成，把改动写回 Mac。','Open your Mac file in Notepad on the study PC. Write your edits back to the original on your Mac.'),
    `<div class="card editor"><div class="framebar">${dots}${file}</div>
      <div class="flowing" aria-live="polite">${[
        ['finder',t('在访达中选中文件','Select a file in Finder'),t('打开方式 → Zephpane','Open with → Zephpane')],
        ['zephpane',t('发送到书房工作站','Send to Study PC'),t('仅发送选中的文件，编辑后写回 Mac。','Send only this file and return the edits to your Mac.')],
        ['note',t('在 Windows 记事本中编辑','Edit in Windows Notepad'),t('周五下午三点，演示窗口融合。','Show window fusion on Friday at 3 pm.')],
        ['finder',t('已写回 Mac','Written back to Mac'),t('文稿 / 项目笔记.txt','Documents / Project notes.txt')],
        ['finder',t('保留原件，另存副本','Original preserved, copy saved'),t('文稿 / 项目笔记 - 副本.txt','Documents / Project notes - copy.txt')]
      ].map(([a,b,c],i)=>`<div ${i?'hidden':''}>${app(a)}<strong>${b}</strong><p>${c}</p></div>`).join('')}</div>
      ${tabs('document',t('文档操作','Document workflow'),[t('选文件','Select'),t('确认','Send'),t('编辑','Edit'),t('写回','Return')])}
      <label class="check"><input type="checkbox">${t('模拟原件已变化','Simulate a changed original')}</label></div>`,'split reverse');
  const assistant=section('agent',t('只把这个窗口|交给助手。','Give your agent|a single window.'),
    t('选中记事本，决定 AI 助手能看什么、能做什么。想自己继续时，随时接管。','Choose the window your AI assistant can see and what it may do. Take over whenever you like.'),
    `<div class="columns"><div class="card permission">
    <div class="row"><strong>${t('窗口授权','Window permissions')}</strong><span>MCP</span></div>
    <div class="picked">${app('note')} ${file} · ${apps.note}</div>
    ${[t('允许查看窗口','View this window'),t('允许键盘和鼠标输入','Allow keyboard and mouse')].map((label,i)=>`<label class="row">${label}<input class="switch" type="checkbox" ${i?'':'checked'}></label>`).join('')}
    <div class="row"><output aria-live="polite">${[t('已撤销','Revoked'),t('仅查看','View only'),t('允许操作','Control allowed'),t('已暂停','Paused')].map((s,i)=>`<span ${i===1?'':'hidden'}>${s}</span>`).join('')}</output>
    <button class="btn small" data-label="${t('继续','Resume')}">${t('暂停助手','Pause agent')}</button></div></div>
    ${points([[t('选定窗口','Limit the scope'),t('把权限限定在本次工作需要的窗口内。','Share just the windows the task requires.')],[t('分开授权','Separate permissions'),t('查看与输入可以分别控制。试试左侧的开关。','Try the switches for viewing and input.')],[t('随时接管','Stay in control'),t('暂停助手，或取消查看权限来结束本次授权。','Pause the assistant or revoke its access.')]])}</div>`);
  const workspace=section('workspace',t('一键打开|常用的这组应用。','Your favorite apps,|one click away.'),
    t('把记事本和资源管理器存成「写报告」。再点一次，按你排好的顺序打开。','Save Notepad and Explorer as a workspace. Reopen them in order with one click.'),
    `<div class="columns"><div class="console"><div class="framebar">${dots}${t('写报告','Reports')} · ${computer}</div>
    <div class="jobs">${[['note',apps.note],['explorer',apps.explorer]].map(([a,label],i)=>`<div><span>0${i+1}</span>${app(a)} ${label} ${icons('check')}</div>`).join('')}</div>
    <button class="btn">${icons('play')} ${t('恢复工作区','Restore workspace')}</button></div>
    ${points([[t('应用组合','App groups'),t('按任务收好一组应用，给它起个名字。','Organize apps by task.')],[t('启动顺序','Launch order'),t('先打开需要写字的窗口，再找资料。','Start with your notes, then your references.')],[t('屏幕布局','Display layouts'),t('内置屏和外接屏可以记住各自的排列。','Remember different layouts for different displays.')]])}</div>`);
  const files=section('files',t('两台电脑之间，|拖一下。','Across computers,|in a single drag.'),
    t('把文件从访达拖进资源管理器，也可以从另一边拖回来。只想取个文件，可以单独连接文件传输。','Drag files between Finder and File Explorer in either direction. Or start a file-only session.'),
    `<div class="card transfer"><div class="destinations"><div>${app('finder')} Mac</div><div>${app('explorer')} Windows</div></div>
    <div class="track"><button class="payload">${app('note')} ${file}</button></div>
    <button class="btn alt small move">${icons('arrow')}<span>${t('发送到 Windows','Send to Windows')}</span><span hidden>${t('发送到 Mac','Send to Mac')}</span></button></div>`,'split');
  const network=section('network',t('这次连接，|走的哪条路？','Which route|does it take?'),
    t('画面有点卡？打开连接体检，看看两台电脑之间是直连还是中继，再检查画质和声音。','Open connection diagnostics to see your route and check the video and audio settings.'),
    `<div class="card routes"><div class="row"><h3><span>${t('直连','Direct')}</span><span hidden>${t('中继','Relay')}</span></h3>
    ${tabs('route',t('示例线路','Example routes'),[t('直连','Direct'),t('中继','Relay')])}</div>
    <div class="pathway"><strong>Mac</strong><i></i><b>TURN</b><i></i><strong>Windows</strong></div>
    <p class="fine">${t('线路示意 · 实际路径以本次连接详情为准。','Example routes · See session details for the actual route.')}</p></div>`);
  const choices=[
    ['keyboard',t('键盘','Keyboard'),'⌥ Space',t('在融合视图中打开或收起 Windows 开始菜单。','Open or close Windows Start in fusion view.')],
    ['zoom',t('触控板','Trackpad'),t('捏合','Pinch'),t('直接捏合缩放应用内容，按住 ⌥ 捏合缩放本地画面。','Pinch to zoom app content. Hold ⌥ to zoom the local view.')],
    ['sound',t('声音','Sound'),t('远端声音','Remote audio'),t('按会话选择是否播放远端声音。','Choose whether to play sound from this session.')],
    ['monitor',t('显示器','Display'),'1 ∶ 1',t('按原始像素查看整屏画面，放大后按住 ⌥ 拖动。','View at native resolution. Hold ⌥ and drag to pan.')],
    ['clipboard',t('剪贴板','Clipboard'),t('同步方向','Sync direction'),t('按需选择双向、单向或关闭同步。','Enable both directions, one direction, or neither.')],
    ['shield',t('隐私屏','Privacy screen'),'Ctrl + Alt + P',t('本人设备获准后可启用。Windows 本机可用此快捷键退出。','For authorized personal devices. Exit locally on Windows with this shortcut.')]
  ];
  const controls=section('controls',t('按你熟悉的方式|操作。','Work your way.'),
    t('键盘、触控板、声音和画质，都能按这台设备的习惯设置。','Adjust shortcuts, gestures, audio and video for each computer.'),
    `<div class="settings">${tabs('settings',t('偏好设置','Preferences'),choices.map(x=>x[1]))}<div class="card detail" aria-live="polite">
    ${choices.map(([icon,label,title,text],i)=>`<div ${i?'hidden':''}>${icons(icon)}<small>${label}</small><h3>${title}</h3><p>${text}</p></div>`).join('')}</div></div>`);
  const hosting=section('hosting',t('在家直接连，|在外也能接上。','At home or away.'),
    t('同一局域网可以用配对码。想在外面连接自己的设备，可以部署自己的账号和中继服务。','Pair with a code on your local network. Self-host your account and relay services for remote access.'),
    `<div class="card layers">${[
      [t('手边的电脑','Your device'),'macOS','Windows','Linux'],
      [t('建立连接','Set up'),t('附近配对','Nearby pairing'),t('自建账号与信令','Self-hosted accounts and signaling')],
      [t('画面和输入','Video and input'),t('设备直连','Direct'),'TURN '+t('中继','relay')],
      [t('另一台电脑','Other device'),'Windows','macOS','Linux']
    ].map(([key,...tags])=>`<div><strong>${key}</strong><div>${tags.map(x=>`<span>${x}</span>`).join('')}</div></div>`).join('')}</div>
    ${button(t('自建部署指南','Self-hosting guide'),links.host,'launch',true)}`);
  const help=`<section class="section wrap help" id="assistance">${[['devices',t('连自己的电脑。','Your computers.'),t('选一台已授权的设备，回到上次用的视图。','Return to the last view on a trusted computer.')],['assist',t('帮别人一次。','Help someone.'),t('对方确认本次允许的操作，结束后这次授权就失效。','They approve your access for just this session.')]].map(([anchor,h,p])=>`<a class="card reveal" href="${href('guide')}#${anchor}"><h2>${h}</h2><p>${p}</p>${icons('arrow')}</a>`).join('')}</section>`;
  const compatibility=section('compatibility',t('手边是哪台，|要连哪台？','What connects|to what?'),
    t('选出两台电脑，看看可以怎样一起用。','Choose a pair to check current support.'),matrix(t,href));
  const end=`<section id="get" class="section wrap outro">${heading(t('从手边这台开始。','Start here.'),t('在两台电脑上装好 Zephpane，先连一次试试。','Install Zephpane on both computers to get started.'))}
    <div class="actions">${button(t('下载 Zephpane','Download Zephpane'),href('download'),'download')}${button(t('在 GitHub 上查看','View on GitHub'),links.repo,'git',true)}</div></section>`;
  return [hero,devices,desktop,displays,doc,assistant,workspace,files,network,controls,hosting,help,compatibility,end].join('\n');
}
function points(items){
  return `<div class="points">${items.map(([title,text])=>`<div><h3>${title}</h3><p>${text}</p></div>`).join('')}</div>`;
}
