#pragma once
#include "Config.h"
#include "NativeText.h"

// Single-file controls are intentional. Mobile pickers can hide the camera in
// multi-select mode. Keep both inputs mounted when the counter changes.
namespace PhotoPicker {
inline constexpr char markup[] = R"PHOTO(
<style>
.photo-row{display:flex;align-items:center;flex-wrap:wrap;max-width:820px;margin:0 auto 6px}
.photo-row button.photo-action,.photo-row .thumb{display:inline-flex;align-items:center;justify-content:center;position:relative;min-height:38px;margin:2px 5px 2px 0;border:1px solid var(--line);background:var(--surface-2);color:var(--fg);font:inherit;font-size:13px;border-radius:10px;padding:0 10px;cursor:pointer}
.photo-row button:disabled{opacity:.5;cursor:default}
.photo-row .thumb{padding:0;width:38px;overflow:hidden}
.photo-row img{width:36px;height:36px;object-fit:cover}
.photo-row .thumb span{position:absolute;right:0;top:0;border-radius:0 0 0 7px;font:16px/18px sans-serif;width:18px;background:#000b;color:white}
.photo-row #pics{display:contents}
.photo-row #photoStatus{font-size:12px;color:var(--dim);margin-right:6px}
</style>
<div class="photo-row" role="group" aria-label="添加照片">
  <input id="camera" type="file" accept="image/*" capture="environment" hidden>
  <input id="pic" type="file" accept="image/*" hidden>
  <button id="cameraBtn" type="button" class="photo-action">拍照</button>
  <button id="picBtn" type="button" class="photo-action">上传照片</button>
  <span id="photoStatus" role="status" aria-live="polite"></span>
  <div id="pics"></div>
</div>
<script>
window.photoPicker=(function(){
  var get=function(id){return document.getElementById(id)};
  var camera=get('camera'),album=get('pic'),take=get('cameraBtn'),choose=get('picBtn'),
      box=get('pics'),status=get('photoStatus'),limit=@@PHOTO_LIMIT@@;
  var photos=[],pending='',running=false;
  function update(){
    var locked=running||!!pending;
    take.disabled=choose.disabled=camera.disabled=album.disabled=locked||photos.length>=limit;
    if(get('send'))get('send').disabled=locked;
    status.textContent=pending||photos.length+'/'+limit;
    box.textContent='';
    photos.forEach(function(photo,i){
      var button=document.createElement('button'),img=document.createElement('img'),x=document.createElement('span');
      button.type='button';button.className='thumb';button.disabled=locked;
      button.title='移除第 '+(i+1)+' 张照片';button.setAttribute('aria-label',button.title);
      img.src=photo.url;img.alt='';x.textContent='×';
      button.appendChild(img);button.appendChild(x);box.appendChild(button);
      button.onclick=function(){remove(photo)};
    });
  }
  async function request(path,method,body){
    var ctl=new AbortController(),timer=setTimeout(function(){ctl.abort()},30000);
    try{
      var r=await fetch(path,{method:method,body:body,cache:'no-store',signal:ctl.signal,
        headers:body?{'Content-Type':'image/jpeg'}:{}});
      if(method==='DELETE'&&r.status===404)return;
      if(r.status===403)throw Error('当前账号没有上传照片的权限');
      var data=await r.json();
      if(!r.ok||!data.ok)throw Error(data.message||'照片操作失败，请重试');
      return data;
    }finally{clearTimeout(timer)}
  }
  async function shrink(file){
    var url=URL.createObjectURL(file),img=new Image();
    try{
      await new Promise(function(resolve,reject){
        img.onload=resolve;img.onerror=function(){reject(Error('无法读取照片，请选择其他照片'))};img.src=url;
      });
      var w=img.naturalWidth,h=img.naturalHeight,s=Math.min(1,768/Math.max(w,h));
      var canvas=document.createElement('canvas');
      canvas.width=Math.max(1,Math.round(w*s));canvas.height=Math.max(1,Math.round(h*s));
      canvas.getContext('2d').drawImage(img,0,0,canvas.width,canvas.height);
      var blob=await new Promise(function(resolve){canvas.toBlob(resolve,'image/jpeg',0.72)});
      if(!blob)throw Error('无法压缩照片');
      return blob;
    }finally{URL.revokeObjectURL(url)}
  }
  async function add(){
    var file=this.files&&this.files[0];
    this.value='';
    if(!file||running||pending||photos.length>=limit)return;
    pending='上传中…';update();
    try{
      var jpeg=await shrink(file);
      var data=await request('/api/image','POST',jpeg);
      photos.push({id:data.id,url:URL.createObjectURL(jpeg)});
    }catch(e){alert(e.message||'上传失败')}
    finally{pending='';update()}
  }
  async function remove(photo){
    if(running||pending)return;
    pending='移除中…';update();
    try{
      await request('/api/image'+(photo?'?id='+encodeURIComponent(photo.id):''),'DELETE');
      photos=photos.filter(function(p){
        if(photo&&p!==photo)return true;
        URL.revokeObjectURL(p.url);return false;
      });
    }catch(e){alert('未能移除照片，请重试。'+e.message)}
    finally{pending='';update()}
  }
  take.onclick=function(){camera.click()};
  choose.onclick=function(){album.click()};
  camera.onchange=album.onchange=add;
  update();
  return {pending:function(){return !!pending},hasPhotos:function(){return photos.length>0},
          setBusy:function(value){running=value;update()},clear:function(){if(photos.length)remove()}};
})();
</script>
)PHOTO";

inline void insert(String& page) {
  page.replace("@@PHOTOS@@", markup);
  page.replace("@@PHOTO_LIMIT@@", String(IMAGE_MAX_COUNT));
}
}
