#pragma once
constexpr char controlPage[] = R"HTML(<!doctype html>
<html lang="ru"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>POV-дисплей</title>
<style>
body{margin:32px auto;padding:0 16px;max-width:600px;background:#111923;color:#f2f5fb;font:17px system-ui}
h1{font-size:1.6em}#status{padding:16px;background:#212c39;border-radius:10px;line-height:1.65}
nav{display:grid;grid-template-columns:repeat(auto-fit,minmax(145px,1fr));gap:8px;margin:16px 0}
button{font:inherit;border:1px solid #5e7693;background:#223247;color:inherit;border-radius:8px;padding:10px}
button[aria-pressed=true]{background:#284c70;border-color:#8bc8ff}
#stop{background:#6d282c;border-color:#cd6572}#message{min-height:1.5em}small{color:#becbda}
#diagnostics{margin-top:16px;padding:14px;background:#212c39;border-radius:10px}
#diagnostics summary{cursor:pointer}
#report{white-space:pre-line;line-height:1.65}
#logText{display:block;box-sizing:border-box;width:100%;margin-top:10px;background:#111923;color:inherit;border:1px solid #5e7693;border-radius:6px;padding:8px;font:13px monospace}
a{color:#acd3ff}
#radarForm{margin:14px 0 18px}
#radarForm label{display:block;margin-bottom:6px}
#radarText{box-sizing:border-box;width:min(100%,340px);margin:0 6px 8px 0;padding:9px;font:inherit;color:inherit;background:#111923;border:1px solid #5e7693;border-radius:6px}
</style>
<h1>POV-дисплей</h1>
<div id="status" aria-live="polite">Соединение со статором…</div>
<nav aria-label="Изображения">
<button data-scene="1">1 · МФТИ</button><button data-scene="2">2 · Часы</button>
<button data-scene="3">3 · ФЭФМ</button><button data-scene="4">4 · Портрет</button>
<button data-scene="5">5 · Чихающий кот</button><button data-scene="6">6 · Чебурек</button>
<button data-scene="7">7 · Nyan Cat</button><button data-scene="8">8 · Радар</button>
<button data-scene="9">9 · Танец Shigure Ui</button><button data-scene="10">10 · Бегущая строка</button><button data-scene="0">0 · По очереди</button>
</nav>
<form id="radarForm">
  <label for="radarText">Текст бегущей строки</label>
  <input id="radarText" name="text" maxlength="32" value="POV-19">
  <button>Отправить текст</button>
</form>
<button id="stop">Остановить мотор</button>
<p id="message" role="status"></p>
<details id="diagnostics" open>
<summary>Диагностика</summary>
<p id="report">Ожидаем показания…</p>
<button id="readLog">Показать журнал</button> <a href="/log">Открыть текст</a>
<div id="logPanel" hidden>
  <textarea id="logText" rows="9" readonly aria-label="Журнал статора"></textarea>
  <button id="copyLog">Скопировать</button>
  <span id="copyState" role="status"></span>
</div>
</details>
<script>
const statusBox=document.querySelector('#status'), message=document.querySelector('#message');
const labels=['По очереди','МФТИ','Часы','ФЭФМ','Портрет','Чихающий кот','Чебурек','Nyan Cat','Радар','Танец Shigure Ui','Бегущая строка'];
const states={WAIT:'Ожидание',START:'Разгон',RUN:'Вращение',LIMIT:'Предел PWM',STOP:'Остановлен'};
async function post(route, fields){
  const response=await fetch(route,{method:'POST',body:new URLSearchParams(fields)});
  if(!response.ok) throw Error(response.status);
}
for(const button of document.querySelectorAll('[data-scene]')){
  button.onclick=async()=>{
    try{await post('/scene',{id:button.dataset.scene});message.textContent='Изображение выбрано';}
    catch{message.textContent='Команда не подтверждена';}
  };
}
const radarInput=document.querySelector('#radarText');
fetch('/radar-text',{cache:'no-store'}).then(r=>{
  if(!r.ok) throw Error(r.status);
  return r.text();
}).then(text=>{if(radarInput.value===radarInput.defaultValue) radarInput.value=text;}).catch(()=>{});
document.querySelector('#radarForm').onsubmit=async event=>{
  event.preventDefault();
  try{await post('/radar-text',{text:radarInput.value});message.textContent='Текст принят. Выбери «10 · Бегущая строка».';}
  catch{message.textContent='Текст не принят. Проверь связь и длину строки.';}
};
document.querySelector('#stop').onclick=async()=>{
  try{await post('/stop',{});message.textContent='Команда остановки принята';}
  catch{message.textContent='Команда не подтверждена. Используй кнопку STOP на установке.';}
};
const reasonLabels={
  NO_TACH_AT_START:'За время разгона частота не достигла 10 Гц',
  LINK_LOST:'Пропала телеметрия или перезапустился ротор',
  HALL_LOST:'Пропал сигнал Холла',
  OVERSPEED:'Превышен порог скорости',
  STOP:'Нажата кнопка STOP',
  SERIAL_STOP:'Остановка через USB',
  WEB_STOP:'Остановка с панели',
  NETWORK_INIT:'Ошибка запуска Wi‑Fi или сервиса',
  PWM_INIT:'Ошибка запуска PWM',
  'RESET: POWER CYCLE':'Двигатель заблокирован после сброса статора'
};
const report=document.querySelector('#report'), logText=document.querySelector('#logText');
const copyState=document.querySelector('#copyState');
document.querySelector('#readLog').onclick=async()=>{
  document.querySelector('#logPanel').hidden=false;
  copyState.textContent='Загрузка…';
  try{
    const response=await fetch('/log',{cache:'no-store'});
    if(!response.ok) throw Error(response.status);
    logText.value=await response.text();
    copyState.textContent='';
  }catch{copyState.textContent='Журнал недоступен';}
};
document.querySelector('#copyLog').onclick=()=>{
  if(!logText.value) return;
  logText.focus();
  logText.select();
  logText.setSelectionRange(0,logText.value.length);
  let copied=false;
  try{copied=document.execCommand('copy');}catch{}
  copyState.textContent=copied?'Скопировано':'Текст выделен. Выбери «Копировать».';
};
async function update(){
  try{
    const response=await fetch('/status',{cache:'no-store'});
    const s=await response.json();
    const speed=s.hall?s.hz.toFixed(2)+' Гц':'—';
    statusBox.textContent=`${states[s.state]||s.state} · ${speed} · PWM ${s.pwm} мкс\nРотор: ${s.online?'на связи':'нет связи'} · На экране: ${s.active<=0?'—':labels[s.active]}${s.reason?' · '+s.reason:''}`;
    statusBox.style.whiteSpace='pre-line';
    const packet=s.packet_age_ms<0?'ещё не получен':s.packet_age_ms+' мс назад';
    const median=s.median_us?s.median_us+' мкс':'—';
    const peaks=s.peak_hz?s.peak_hz.toFixed(2)+' Гц':'—';
    const stop=s.reason?'\nОстановка: '+(reasonLabels[s.reason]||s.reason):'';
    report.textContent='Холл: '+(s.hall?'есть':'нет')+' · Медиана периода: '+median
      +'\nПоследний пакет: '+packet+'\nМаксимум с включения: '+peaks+' · PWM '+s.peak_pwm+' мкс'
      +'\nWi‑Fi: '+s.wifi+' · Сброс: '+s.reset+(s.brownout?' (просадка питания)':'')
      +' · '+(s.uptime_ms/1000).toFixed(0)+' с работы'+stop;
    for(const button of document.querySelectorAll('[data-scene]')){
      button.setAttribute('aria-pressed',Number(button.dataset.scene)===s.requested);
    }
  }catch{statusBox.textContent='Нет ответа от статора';}
  setTimeout(update,700);
}
function syncClock(){
  const now=new Date();
  const localSeconds=Math.floor(now.getTime()/1000)-60*now.getTimezoneOffset();
  post('/clock',{seconds:localSeconds}).catch(()=>{});
}
syncClock();
setInterval(syncClock,30000);
update();
</script></html>)HTML";
