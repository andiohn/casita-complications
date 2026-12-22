// Casita Complications — phone half.
//
// Fills six complication slots on the watch. Each slot is one of:
//   auto   — the next of the user's preferred readings (preferences/complications)
//   source — one plugin source the user picked (category / item / property)
//   ha     — a Home Assistant entity, read over the REST API
//   off    — nothing
//
// The watch tells us how big its slots are; we only send a value when it
// changes, so an idle face costs no Bluetooth traffic.

var SLOT_COUNT = 6;
var IMAGE = 'image';
var VALUE = 'value';
var KIND_SHAPES = { image: ['image', 'icon'], value: ['numericValue', 'shortText'] };

// The settings page is config.html in this repo, served by GitHub Pages.
// After you publish the repo: Settings -> Pages -> Deploy from branch -> main / root,
// then put your own address here (see README, "Publish the settings page").
var CONFIG_URL = 'https://YOUR-GITHUB-USER.github.io/casita-complications/config.html';

var DEFAULTS = {
  seconds: 0,          // 0 off, 1 every 5 s, 2 every 15 s
  top: 0,              // 0 three slots, 1 one slot, 2 off
  bottom: 0,
  theme: 0,            // 0 dark, 1 light
  accent: 0,
  haUrl: '',           // e.g. https://homeassistant.local:8123
  haToken: '',
  haRefresh: 5,        // minutes between Home Assistant polls
  slots: []
};

var settings = JSON.parse(JSON.stringify(DEFAULTS));
var imageSize = 40;
var preferred = [];
var subscriptions = [];
var sentPixels = [];
var lastSent = [];
var haTimer = null;

function log(m) { console.log('[CasitaComp] ' + m); }

function load() {
  try {
    var raw = localStorage.getItem('casita-complications');
    if (raw) {
      var saved = JSON.parse(raw);
      for (var k in DEFAULTS) if (saved[k] !== undefined) settings[k] = saved[k];
    }
  } catch (e) { log('load: ' + e); }
  while (settings.slots.length < SLOT_COUNT) settings.slots.push({ mode: 'auto' });
}

function save() {
  try { localStorage.setItem('casita-complications', JSON.stringify(settings)); } catch (e) {}
}

function slotConfig(i) {
  var s = settings.slots[i] || { mode: 'auto' };
  if (!s.mode) s.mode = 'auto';
  return s;
}

function textOf(payloads) {
  return payloads && payloads.shortText ? payloads.shortText.text : '';
}

function bytesOf(base64) {
  var binary = atob(base64);
  var bytes = [];
  for (var i = 0; i < binary.length; i++) bytes.push(binary.charCodeAt(i));
  return bytes;
}

function send(message, done) {
  Pebble.sendAppMessage(message, function () { if (done) done(); }, function (e) {
    log('sendAppMessage failed: ' + JSON.stringify(e));
  });
}

function sendSettings() {
  send({
    SECONDS_MODE: settings.seconds,
    TOP_MODE: settings.top,
    BOTTOM_MODE: settings.bottom,
    THEME: settings.theme,
    ACCENT: settings.accent
  });
}

function sendValue(slot, text, label, fill) {
  var key = slot + '|' + text + '|' + label + '|' + fill;
  if (lastSent[slot] === key) return;
  lastSent[slot] = key;
  send({ SLOT_INDEX: slot, SLOT_TEXT: text || '', SLOT_LABEL: label || '', SLOT_FILL: fill });
}

function sendImage(slot, bitmap, label) {
  if (!bitmap || !bitmap.pixels) return;
  if (sentPixels[slot] === bitmap.pixels) return;
  sentPixels[slot] = bitmap.pixels;
  lastSent[slot] = null;
  send({
    SLOT_INDEX: slot,
    SLOT_LABEL: label || '',
    ICON_WIDTH: bitmap.width,
    ICON_HEIGHT: bitmap.height,
    ICON_PALETTE: bytesOf(bitmap.palette),
    ICON_PIXELS: bytesOf(bitmap.pixels)
  }, null);
}

// ---------------------------------------------------------------- plugins

function declaredShapes(reading) {
  var shapes = [];
  Pebble.enumeratePlugins().forEach(function (plugin) {
    plugin.sources.forEach(function (source) {
      if (source.category !== reading.category || source.items.indexOf(reading.item) === -1) return;
      shapes = shapes.concat((source.properties || {})[reading.property] || []);
    });
  });
  return shapes;
}

function offers(reading, kind) {
  var shapes = declaredShapes(reading);
  return KIND_SHAPES[kind].some(function (shape) { return shapes.indexOf(shape) !== -1; });
}

function defaultKind(reading) {
  if (offers(reading, IMAGE)) return IMAGE;
  if (offers(reading, VALUE)) return VALUE;
  return null;
}

function labelOf(instance, reading) {
  return (instance && textOf(instance.properties.name)) || reading.property.replace(/_/g, ' ');
}

function onValue(slot, reading, envelope) {
  var instance = envelope.instances[reading.index];
  var payloads = instance && instance.properties[reading.property];
  var number = payloads && payloads.numericValue;
  var text = textOf(payloads) || (number ? Math.round(number.value) + (number.unit || '') : '');
  if (!text) {
    sendValue(slot, '--', labelOf(instance, reading), -1);
    return;
  }
  var hasRange = number && number.min !== undefined && number.max !== undefined && number.max > number.min;
  var fill = hasRange ? Math.round((number.value - number.min) / (number.max - number.min) * 100) : -1;
  sendValue(slot, text, labelOf(instance, reading), Math.max(-1, Math.min(100, fill)));
}

function onImage(slot, reading, envelope) {
  var instance = envelope.instances[reading.index];
  var payloads = (instance && instance.properties[reading.property]) || {};
  sendImage(slot, payloads.image || payloads.icon, labelOf(instance, reading));
}

function subscribeReading(slot, reading, kind) {
  var request = {
    category: reading.category,
    item: reading.item,
    properties: ['name', reading.property],
    onData: function (envelope) {
      if (kind === IMAGE) onImage(slot, reading, envelope);
      else onValue(slot, reading, envelope);
    },
    onError: function (err) {
      log(reading.key + ': ' + err.code);
      sendValue(slot, '--', err.code === 'PERMISSION_DENIED' ? 'Needs permission' : '', -1);
    }
  };
  if (kind === IMAGE) request.iconPixelSize = { w: imageSize, h: imageSize };
  subscriptions.push(Pebble.subscribeToSource(request));
}

// ---------------------------------------------------------------- Home Assistant

function haFetch(entity, cb) {
  if (!settings.haUrl || !settings.haToken || !entity) {
    cb(null);
    return;
  }
  var url = settings.haUrl.replace(/\/+$/, '') + '/api/states/' + encodeURIComponent(entity);
  var xhr = new XMLHttpRequest();
  xhr.open('GET', url, true);
  xhr.setRequestHeader('Authorization', 'Bearer ' + settings.haToken);
  xhr.setRequestHeader('Content-Type', 'application/json');
  xhr.timeout = 10000;
  xhr.onload = function () {
    if (xhr.status < 200 || xhr.status >= 300) {
      log('HA ' + entity + ' -> ' + xhr.status);
      cb(null);
      return;
    }
    try { cb(JSON.parse(xhr.responseText)); } catch (e) { cb(null); }
  };
  xhr.onerror = function () { log('HA ' + entity + ' network error'); cb(null); };
  xhr.ontimeout = function () { log('HA ' + entity + ' timeout'); cb(null); };
  xhr.send();
}

function haText(state, cfg) {
  var raw = state.state;
  var attrs = state.attributes || {};
  var unit = cfg.haUnit || attrs.unit_of_measurement || '';
  var num = parseFloat(raw);
  if (cfg.haDecimals !== undefined && cfg.haDecimals !== null && !isNaN(num)) {
    raw = num.toFixed(cfg.haDecimals);
  }
  if (cfg.haMap) {
    // "on=Open,off=Closed" style mapping.
    var pairs = cfg.haMap.split(',');
    for (var i = 0; i < pairs.length; i++) {
      var kv = pairs[i].split('=');
      if (kv.length === 2 && kv[0].trim() === state.state) return kv[1].trim();
    }
  }
  return raw + (unit ? ' ' + unit : '');
}

function haFill(state, cfg) {
  var num = parseFloat(state.state);
  if (isNaN(num)) return -1;
  var min = cfg.haMin !== undefined && cfg.haMin !== null && cfg.haMin !== '' ? Number(cfg.haMin) : NaN;
  var max = cfg.haMax !== undefined && cfg.haMax !== null && cfg.haMax !== '' ? Number(cfg.haMax) : NaN;
  if (isNaN(min) || isNaN(max) || max <= min) return -1;
  return Math.max(0, Math.min(100, Math.round((num - min) / (max - min) * 100)));
}

function refreshHa() {
  for (var slot = 0; slot < SLOT_COUNT; slot++) {
    (function (slot) {
      var cfg = slotConfig(slot);
      if (cfg.mode !== 'ha' || !cfg.haEntity) return;
      haFetch(cfg.haEntity, function (state) {
        if (!state) {
          sendValue(slot, '--', cfg.haLabel || cfg.haEntity, -1);
          return;
        }
        var label = cfg.haLabel || (state.attributes && state.attributes.friendly_name) || cfg.haEntity;
        sendValue(slot, haText(state, cfg), label, haFill(state, cfg));
      });
    })(slot);
  }
}

function scheduleHa() {
  if (haTimer) { clearTimeout(haTimer); haTimer = null; }
  var any = false;
  for (var i = 0; i < SLOT_COUNT; i++) if (slotConfig(i).mode === 'ha') any = true;
  if (!any) return;
  var minutes = settings.haRefresh || 5;
  haTimer = setTimeout(function () { refreshHa(); scheduleHa(); }, minutes * 60000);
}

// ---------------------------------------------------------------- assignment

function assign() {
  var autoSlots = [];
  for (var i = 0; i < SLOT_COUNT; i++) if (slotConfig(i).mode === 'auto') autoSlots.push(i);
  var drawable = preferred.filter(defaultKind);
  var out = {};
  var used = 0;
  for (var a = 0; a < autoSlots.length; a++) {
    var reading = drawable[used];
    if (!reading) break;
    out[autoSlots[a]] = { reading: reading, kind: defaultKind(reading) };
    used++;
  }
  return out;
}

function subscribeSlots() {
  subscriptions.forEach(function (s) { try { s.unsubscribe(); } catch (e) {} });
  subscriptions = [];
  sentPixels = [];
  lastSent = [];

  var auto = assign();
  for (var slot = 0; slot < SLOT_COUNT; slot++) {
    var cfg = slotConfig(slot);
    if (cfg.mode === 'off') {
      sendValue(slot, '', '', -1);
      continue;
    }
    if (cfg.mode === 'ha') continue;  // filled by refreshHa()
    if (cfg.mode === 'source' && cfg.category && cfg.item && cfg.property) {
      var reading = {
        category: cfg.category,
        item: cfg.item,
        index: cfg.index || 0,
        property: cfg.property
      };
      reading.key = [reading.category, reading.item, reading.index, reading.property].join('/');
      subscribeReading(slot, reading, cfg.kind === IMAGE ? IMAGE : VALUE);
      continue;
    }
    if (auto[slot]) subscribeReading(slot, auto[slot].reading, auto[slot].kind);
    else sendValue(slot, '', '', -1);
  }
  refreshHa();
  scheduleHa();
}

function onPreferred(envelope) {
  preferred = envelope.instances.map(function (instance) {
    var p = instance.properties;
    var reading = {
      category: textOf(p.category),
      item: textOf(p.item),
      index: p.index && p.index.numericValue ? p.index.numericValue.value : 0,
      property: textOf(p.property)
    };
    reading.key = [reading.category, reading.item, reading.index, reading.property].join('/');
    return reading;
  });
  subscribeSlots();
}

// ---------------------------------------------------------------- lifecycle

function hello(retries) {
  Pebble.sendAppMessage({ HELLO: 1 }, function () {}, function () {
    if (retries === 0) return;
    setTimeout(function () { hello(retries === undefined ? 2 : retries - 1); }, 1000);
  });
}

Pebble.addEventListener('ready', function () {
  load();
  log('ready');
  hello();
  sendSettings();
  Pebble.subscribeToSource({
    category: 'preferences',
    item: 'complications',
    onData: onPreferred,
    onError: function (err) { log('preferences/complications: ' + err.code); }
  });
});

Pebble.addEventListener('appmessage', function (e) {
  var payload = e.payload || {};
  if (payload.IMAGE_SIZE !== undefined && payload.IMAGE_SIZE !== imageSize) {
    imageSize = payload.IMAGE_SIZE;
    log('watch wants ' + imageSize + 'px images');
    subscribeSlots();
  }
  if (payload.REFRESH) {
    refreshHa();
    subscribeSlots();
  }
});

Pebble.addEventListener('showConfiguration', function () {
  // The page reads the current settings from the URL hash, so it opens filled in.
  Pebble.openURL(CONFIG_URL + '#' + encodeURIComponent(JSON.stringify(settings)));
});

Pebble.addEventListener('webviewclosed', function (e) {
  if (!e || !e.response) return;
  var incoming;
  try { incoming = JSON.parse(decodeURIComponent(e.response)); } catch (err) {
    log('bad config: ' + err);
    return;
  }
  // Cancel sends an empty object: keep what we had.
  if (!incoming || Object.keys(incoming).length === 0) return;
  for (var k in DEFAULTS) if (incoming[k] !== undefined) settings[k] = incoming[k];
  save();
  sendSettings();
  subscribeSlots();
});
