// ブラウザ用の 1 ページ（sdweb.cpp が返す）。暗証番号を入れて、一覧・アップロード（複数・フォルダ）・削除・アプリの登録ができる。
#pragma once
static const char kSdWebPage[] PROGMEM = R"HTML(<!doctype html><html lang=ja><meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1">
<title>SD 転送</title><style>
body{font-family:sans-serif;max-width:46em;margin:1em auto;padding:0 1em}h2{margin:1.2em 0 .4em;font-size:1.1em}
input,button{font-size:1em;padding:.4em}table{width:100%;border-collapse:collapse}td{padding:.25em;border-bottom:1px solid #ddd}
td.s{text-align:right;white-space:nowrap}.e{color:#b00}.o{color:#070}progress{width:100%}code{background:#eee;padding:0 .2em}
</style><body><h1>SD 転送</h1>
<p>暗証番号（機器の画面の 6 桁）: <input id=pin size=8 inputmode=numeric> <button onclick=go('/')>開く</button></p>
<div id=msg></div>
<h2>ファイル <code id=cwd>/</code></h2>
<table id=ls></table>
<p><button onclick=mk()>フォルダを作る</button></p>
<h2>アップロード（今のフォルダへ）</h2>
<p>ファイル（複数可）<input type=file id=fs multiple> <button onclick=up('fs')>送る</button></p>
<p>フォルダごと <input type=file id=fd webkitdirectory> <button onclick=up('fd')>送る</button></p>
<progress id=pg value=0 max=1 hidden></progress><div id=pgt></div>
<h2>アプリを登録（/apps/&lt;id&gt;/）</h2>
<p>id（小文字・数字・-・_ 12 字まで）<input id=aid size=12> 名前<input id=anm size=14> 版<input id=aver size=6><br>
説明<input id=ades size=30><br>bin <input type=file id=abin accept=.bin> <button onclick=reg()>登録</button></p>
<h2>SD のアプリ</h2><table id=apps></table>
<script>
var cwd='/',$=function(i){return document.getElementById(i)};
function P(){return $('pin').value||sessionStorage.pin||''}
function enc(p){return p.split('/').map(encodeURIComponent).join('/')}
function say(t,ok){$('msg').className=ok?'o':'e';$('msg').textContent=t}
function api(m,u,body,prog){return new Promise(function(res,rej){var x=new XMLHttpRequest();x.open(m,u);x.setRequestHeader('X-PIN',P());
x.onload=function(){x.status<300?res(x.responseText):rej(new Error(x.status+' '+x.responseText))};x.onerror=function(){rej(new Error('通信できません'))};
if(prog)x.upload.onprogress=function(e){prog(e.loaded,e.total)};x.send(body)})}
function go(p){cwd=p;sessionStorage.pin=P();$('cwd').textContent=p;
api('GET','/api/ls?path='+encodeURIComponent(p)).then(function(t){var d=JSON.parse(t),h='';
if(p!='/')h+='<tr><td colspan=3><a href=# data-p="'+esc(up1(p))+'" onclick="go(this.dataset.p);return false">..</a>';
d.items.sort(function(a,b){return b.d-a.d||a.n.localeCompare(b.n)}).forEach(function(i){var f=(p=='/'?'':p)+'/'+i.n;
h+='<tr><td>'+(i.d?'<a href=# data-p="'+esc(f)+'" onclick="go(this.dataset.p);return false">'+esc(i.n)+'/</a>':'<a href="/api/sd'+enc(f)+'?pin='+P()+'">'+esc(i.n)+'</a>')+
'<td class=s>'+(i.d?'':i.s)+'<td><button data-p="'+esc(f)+'" onclick=del(this.dataset.p)>削除</button>'});$('ls').innerHTML=h;say('',1);apps()}).catch(function(e){say(e.message)})}
function up1(p){var i=p.lastIndexOf('/');return i<=0?'/':p.substring(0,i)}
function esc(s){return s.replace(/[&<>"']/g,function(c){return '&#'+c.charCodeAt(0)+';'})}
function del(p){if(confirm(p+' を削除しますか'))api('DELETE','/api/sd'+enc(p)).then(function(){go(cwd)}).catch(function(e){say(e.message)})}
function mk(){var n=prompt('フォルダ名');if(n)api('POST','/api/mkdir?path='+encodeURIComponent((cwd=='/'?'':cwd)+'/'+n)).then(function(){go(cwd)}).catch(function(e){say(e.message)})}
async function sendOne(f,path){$('pg').hidden=false;$('pgt').textContent=path;await api('PUT','/api/sd'+enc(path),f,function(l,t){$('pg').value=l;$('pg').max=t||1})}
async function up(id){var fl=$(id).files;try{for(var i=0;i<fl.length;i++){var f=fl[i],rel=f.webkitRelativePath||f.name;await sendOne(f,(cwd=='/'?'':cwd)+'/'+rel);$('pgt').textContent=(i+1)+'/'+fl.length+' '+rel}
say(fl.length+' 件送りました',1)}catch(e){say(e.message)}$('pg').hidden=true;go(cwd)}
async function reg(){var id=$('aid').value,f=$('abin').files[0];if(!f||!id){say('id と bin を選んでください');return}
try{await sendOne(f,'/apps/'+id+'/app.bin');var q='?name='+encodeURIComponent($('anm').value||id)+'&version='+encodeURIComponent($('aver').value||'1')+'&description='+encodeURIComponent($('ades').value);
var r=JSON.parse(await api('POST','/api/register/'+encodeURIComponent(id)+q));say('登録しました sha256 '+r.sha256.substring(0,12)+'…',1)}catch(e){say(e.message)}$('pg').hidden=true;go(cwd)}
function apps(){api('GET','/api/apps').then(function(t){var h='';JSON.parse(t).apps.forEach(function(a){h+='<tr><td>'+esc(a.id)+'<td>'+esc(a.name)+'<td>v'+esc(a.version)+'<td class=s>'+a.size});$('apps').innerHTML=h}).catch(function(){})}
if(sessionStorage.pin){$('pin').value=sessionStorage.pin;go('/')}
</script></body></html>)HTML";
