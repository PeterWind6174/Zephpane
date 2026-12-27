import {button,links,matrix,platforms,icons,app,version,packages} from './ui.mjs';
export function renderInfo({name,t,href}){
  const lead=(title,info)=>`<div class="heading"><h1>${title}</h1><p>${info}</p></div>`;
  const article=(title,items)=>`<section class="article"><h2>${title}</h2>${items.map(([key,value])=>`<div><h3>${key}</h3><p>${value}</p></div>`).join('')}</section>`;
  const support=button(t('查看兼容性','Compatibility'),href('compatibility'),'monitor',true);
  const source=button(t('从源码构建','Build from source'),links.build,'git',true);
  const deploy=button(t('自建服务指南','Self-hosting guide'),links.host,'launch',true);
  const guide=button(t('阅读指南','Read the guide'),href('guide'),'arrow',true);
  const requirements=[
    t('Apple 芯片 Mac · 控制端。使用开发签名，尚未公证。','Apple silicon Mac · Controller. Development-signed and not notarized.'),
    t('Windows 11 x64 · 被控端。安装程序尚未签名。','Windows 11 x64 · Host. The installer is unsigned.'),
    t('Linux x64 · 自建服务端。桌面客户端仍在规划中。','Linux x64 · Self-hosted server. The desktop client is planned.')
  ];
  if(name==='download'){
    const installer={
      mac:[t('下载 Mac 版','Download for Mac')+' · DMG',t('将 Zephpane 拖到「应用程序」，打开后添加 Windows 电脑。','Drag Zephpane to Applications, open it and add your Windows PC.')],
      win:[t('下载安装程序','Get installer')+' · EXE',t('安装后打开「允许本机被控」，再从 Mac 添加这台电脑。','After installing, turn on Allow remote access and add this PC from your Mac.')],
      linux:[t('下载服务端','Get server')+' · x64',t('仅用于自建账号与中继服务。解压后请阅读部署指南。','For self-hosted accounts and relays. Extract the archive and follow the deployment guide.')]
    };
    const release=button(t('安装说明与其他版本','Release and other formats'),links.release,'launch',true);
    const choices=platforms.map(([key,label],i)=>`<button class="btn" data-os="${key}">${icons('download')} ${label}</button>
      <dialog id="${key}" aria-labelledby="title-${key}"><form method="dialog"><button class="close" aria-label="${t('关闭','Close')}">${icons('close')}</button></form>
      <h2 id="title-${key}">Zephpane · ${label}</h2><p>${requirements[i]}</p>
      <p>${installer[key][1]}</p>
      <div class="actions">${button(installer[key][0],packages[key],'download')}${key==='linux'?deploy:guide}</div>
      <nav class="package-links"><a class="link" href="${links.release}">${version} · ${t('发行说明','Release notes')}</a>
        <a class="link" href="${packages.checksums}">SHA-256</a></nav></dialog>`).join('');
    return `<div class="download-page wrap">${app('zephpane','Zephpane')}<h1>${t('两台电脑，各装一份。','Install on both computers.')}</h1>
      <p>Zephpane ${version} · ${t('从 Mac 控制 Windows 11。同一局域网内无需自建服务。','Control Windows 11 from your Mac. No server is needed on the same LAN.')}</p>
      <div class="actions">${choices}</div><nav>${release} ${source}</nav>
      <noscript>${guide} ${support}</noscript></div>`;
  }
  let body='';
  if(name==='guide'){
    body=lead(t('指南','Guide'),t('第一次连接，只需三步。下面以 Mac 控制 Windows 为例。','Three steps to connect your Mac to a Windows PC.'))+
    `<section class="steps" id="devices">${[
      [t('准备两台电脑','Prepare both computers'),t('在两台电脑上安装对应版本，并保持 Windows 登录。在 Windows 设备页打开「允许本机被控」。','Install matching versions. Keep Windows signed in and enable remote access on its Devices page.')],
      [t('找到另一台电脑','Find your other computer'),t('同一局域网内，在 Mac 上添加附近设备，输入 Windows 显示的六位配对码。使用自建服务时，可登录同一账号，选择已授权的设备。','On the same network, add a nearby device and enter its six-digit code on your Mac. With a self-hosted account, sign in on both computers and select an authorized device.')],
      [t('选择一个视图','Choose a view'),t('从「应用」打开记事本，或从设备页进入整屏。使用菜单栏面板切换视图。下次连接可以沿用上一次的选择。','Open Notepad from Apps or view the whole desktop from Devices. Switch views from the menu bar and keep your choice next time.')]
    ].map(([h,p],i)=>`<div><b>${i+1}</b><h2>${h}</h2><p>${p}</p></div>`).join('')}</section>`+
    article(t('开始工作','Get to work'),[
      [t('唤回应用','Recall an app'),t('点 Dock 里的应用图标只会唤回该应用。按 ⌥ Space 可开关 Windows 开始菜单。','Choose its Dock icon to bring just that app forward. Press ⌥ Space to toggle Windows Start.')],
      [t('把文档送到另一端','Open a document remotely'),t('从访达选「打开方式 → Zephpane」，确认目标设备和应用，选择编辑后写回。若原件有变化，另存副本。','In Finder choose Open With → Zephpane. Confirm the device and app and select write-back. If the original changes, save a separate copy.')],
      [t('结束连接','Disconnect'),t('先保存文档，再在菜单栏或整屏工具栏中断开。关闭远程应用窗口仍会触发该应用自己的关闭流程。','Save your work and disconnect from the menu bar or desktop toolbar. Closing an app window follows the remote app’s close behavior.')]
    ])+`<div id="assist">${article(t('临时协助','Remote assistance'),[
      [t('只连接这一次','One session'),t('请对方在远程协助页发起本次协助，并在本机核对、批准所需权限。会话结束后，本次临时授权失效。','Ask the other person to start a request and confirm permissions on their computer. Temporary access ends with the session.')]
    ])}</div>`+article(t('常见问题','FAQ'),[
      [t('一定要注册吗？','Do I need an account?'),t('同一局域网可以直接配对。跨网使用需自行配置可达的账号和中继服务。','Pair on your LAN without an account. For remote networks configure a reachable self-hosted service.')],
      [t('找不到弹窗？','Missing a dialog?'),t('在菜单栏面板中选「显示 Windows 弹窗」，或用临时查看检查对应屏幕。','Choose Show Windows dialogs in the menu bar panel, or temporarily inspect that screen.')],
      [t('画面不清楚？','Blurry text?'),t('检查画面缩放与连接体检。高清融合需要 Windows 端的独立虚拟副屏。','Check scaling and connection diagnostics. HD fusion requires a separate virtual display on Windows.')]
    ])+`<div class="actions">${deploy}${support}</div>`;
  }else if(name==='compatibility'){
    body=lead(t('兼容性','Compatibility'),t('先选你正在用的电脑，再选想连接的电脑。下表列出已发布和规划中的方向。','Choose the computer you use and the one you want to connect to. See which pairs are available or planned.'))+
      `<div class="os-list">${platforms.map(([,os],i)=>`<div class="card"><h2>${os}</h2><p>${requirements[i]}</p></div>`).join('')}</div>${matrix(t,href)}`+
      article(t('使用条件','Requirements'),[
        [t('窗口融合','Window fusion'),t('Dock 和菜单栏面板是 Mac 端体验。标准融合可直接呈现远端应用。高清融合需兼容的独立虚拟副屏。','Dock and menu bar integration are Mac features. Standard fusion shows remote apps directly. HD fusion needs a compatible virtual display.')],
        [t('文件与声音','Files and audio'),t('受每次会话的授权范围限制。部分跨应用拖放、文件关联及多屏切换仍在验证中。','Session permissions apply. Some cross-app drag and drop, file associations and display changes are still being tested.')],
        [t('其他方向','Other directions'),t('反向控制、同系统互控和 Linux 各桌面环境尚未发布。自建服务的 Linux 版本不包含桌面客户端。','Reverse, same-platform and Linux desktop support are not released yet. The Linux server is separate from the desktop app.')]
      ])+guide;
  }else{
    body=lead(t('隐私说明','Privacy'),t('这份说明适用于 Zephpane 官网及网页内的交互示例。','This notice covers the Zephpane website and its interactive examples.'))+
      article(t('浏览本站','Browsing this site'),[
        [t('本地偏好','Preferences'),t('明暗主题保存在本机浏览器中。清除站点数据即可删除偏好。语言由当前网址决定。','Your browser stores the chosen theme locally. Clear site data to remove it. The URL determines your language.')],
        [t('演示数据','Demo data'),t('示例窗口、文件与连接均在网页内模拟。本站不读取真实文件，不访问你的桌面，也不建立远控连接。','Examples use simulated windows, files and routes. The site does not read your files, access your desktop or start remote sessions.')],
        [t('外部链接','External links'),t('字体和演示素材由本站提供。访问 GitHub 后适用该网站的隐私政策。自建服务由相应的运营者管理。','Fonts and visuals are served locally. GitHub’s privacy policy applies when you visit GitHub. Your own operator manages self-hosted services.')]
      ]);
  }
  return `<div class="wrap docs">${body}</div>`;
}
