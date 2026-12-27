import {readFileSync, writeFileSync, mkdirSync, cpSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {renderHome} from './src/home.mjs';
import {renderInfo} from './src/info.mjs';
import {icons, links} from './src/ui.mjs';

const here=fileURLToPath(new URL('.',import.meta.url));
const output=here+'../build/website/';
mkdirSync(output,{recursive:true});
cpSync(here+'public',output,{recursive:true});
const locales={'zh-hans':'简体中文','zh-hant':'繁體中文',en:'English'};
const pages=['','guide','compatibility','download','privacy'];
const tr=JSON.parse(readFileSync(here+'src/zh-hant.json','utf8'));
const site=new URL(process.env.SITE_URL || 'http://127.0.0.1:4173/');
const cover=new URL('/media/fusion.jpg',site).href;
const locations=[];
for(const [lang,language] of Object.entries(locales)){
  const en=lang==='en';
  const t=(cn,eng)=>en?eng:lang==='zh-hant'?(tr[cn]??cn):cn;
  const coverAlt=t('Mac 桌面上并排的 Windows 记事本、文件资源管理器和访达','Windows Notepad and File Explorer alongside Finder on a Mac');
  for(const name of pages){
    const route=(key,page=name)=>'/'+key+'/'+(page?page+'/':'');
    const href=page=>route(lang,page);
    const canonical=new URL(href(name),site).href;
    const labels={'':t('跨平台远程桌面与窗口融合','Remote desktops and seamless windows'),
      guide:t('指南','Guide'),compatibility:t('兼容性','Compatibility'),download:t('下载','Download'),privacy:t('隐私说明','Privacy')};
    const title='Zephpane · '+labels[name];
    const description=t('从一台电脑上使用另一台电脑的应用。探索 Zephpane 的窗口融合、整屏控制、文件协作和自建服务。','Use apps on another computer alongside your own. Explore window fusion, full desktops, file transfers and self-hosting.');
    const alternatives=Object.keys(locales).map(k=>`<link rel="alternate" hreflang="${k}" href="${new URL(route(k),site)}">`).join('\n');
    const localLink=(id)=>`<a ${name===id?'aria-current="page"':''} href="${href(id)}">${labels[id]}</a>`;
    const body=(name?renderInfo:renderHome)({name,t,en,lang,href});
    const html=`<!doctype html>
<html lang="${lang}" class="${en?'latin':'cjk'}">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>${title}</title>
<meta name="description" content="${description}">
<meta property="og:site_name" content="Zephpane">
<meta property="og:type" content="website">
<meta property="og:title" content="${title}">
<meta property="og:description" content="${description}">
<meta property="og:url" content="${canonical}">
<meta property="og:image" content="${cover}">
<meta property="og:image:alt" content="${coverAlt}">
<meta name="twitter:card" content="summary_large_image">
<link rel="canonical" href="${canonical}">
${alternatives}
<link rel="icon" href="/media/zephpane.svg">
<meta name="theme-color" content="#f7f9fc">
<script>try{const mode=localStorage.getItem('zp-mode');if(mode)document.documentElement.dataset.mode=mode}catch{}</script>
${en?'':'<link rel="preload" as="font" crossorigin href="/fonts/serif.woff2">'}
<link rel="stylesheet" href="/base.css">
${!name?'<link rel="preload" href="/media/folds.svg" as="image"><link rel="stylesheet" href="/home.css"><link rel="stylesheet" href="/demos.css"><link rel="modulepreload" href="/lens.js">':''}
<script type="module" src="/site.js" onerror="document.querySelector('#intro')?.classList.remove('live')"></script>
</head>
<body id="top">
<header>
<nav class="glass brandbar" aria-label="${t('主导航','Main')}">
<a class="brand" href="${name?href(''):'#top'}"><img src="/media/zephpane.svg" width="36" height="36" alt=""><span>Zephpane</span></a>
<div class="navlinks">${localLink('guide')}${localLink('compatibility')}</div>
</nav>
<div class="glass tools">
<details class="languages"><summary title="${language}" aria-label="${t('语言','Language')}">${icons('globe')}</summary><div class="language-menu">
${Object.entries(locales).map(([key,label])=>`<a lang="${key}" href="${route(key)}" ${lang===key?'aria-current="page"':''}>${label}</a>`).join('')}
</div></details>
<button id="theme" aria-label="${t('切换明暗主题','Toggle theme')}" title="${t('切换明暗主题','Toggle theme')}">${icons('theme')}</button>
<a class="git" href="${links.repo}" aria-label="GitHub" title="GitHub">${icons('git')}</a>
${name==='download'?'':`<a class="get" href="${href('download')}" aria-label="${labels.download}">${icons('download')}<span>${labels.download}</span></a>`}
</div>
</header>
<main>${body}</main>
<footer class="wrap"><div><span>© 2026 Zephpane</span><nav>
${localLink('guide')}${localLink('compatibility')}<a href="${links.host}">${t('自建','Self-host')}</a><a href="${links.license}">${t('许可','License')}</a><a href="${links.issues}">${t('反馈','Feedback')}</a>${localLink('privacy')}
</nav></div><small>${t('当前版本支持 Mac 控制 Windows 11。部分交互演示展示后续规划。','The current release lets a Mac control Windows 11. Some interactive demos preview planned features.')}</small></footer>
</body></html>`;
    const dir=output+href(name).slice(1);
    mkdirSync(dir,{recursive:true});
    writeFileSync(dir+'index.html',html);
    locations.push(canonical);
    if(!name && lang==='zh-hans')writeFileSync(output+'index.html',html);
  }
}
writeFileSync(output+'sitemap.xml',`<?xml version="1.0" encoding="UTF-8"?>
<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">${locations.map(url=>`<url><loc>${url}</loc></url>`).join('\n')}</urlset>`);
console.log('Built',locations.length,'localized pages in',output);
