/* Dragons, Dragons, Dragons: the dragon library.

   Each dragon is one picture in art/dragons/<type>/ named by its characteristics:
       <type>_<body color>_<secondary color>_<size>_<personality>.png
   for example  art/dragons/amphiptere/amphiptere_green_yellow_large_curious.png
   The list of finished dragons lives in art/dragons/catalog.txt (one file name per line,
   optionally followed by " | Name"). The clues are written from the characteristics,
   so they always match the creature in the picture. */
(function () {
  var TYPES = [
    { key: 'dragon', name: 'Dragon', legs: 4, feet: 'claws', wings: 'bat', scales: 'scales', sec: 'wing',
      blurb: 'Four legs and great bat-like wings: the classic dragon.',
      special: 'A cave mouth blackened by fire, with a few gold coins glinting in the ashes. Something here guards a treasure hoard.' },
    { key: 'drake', name: 'Drake', legs: 4, feet: 'claws', wings: 'none', scales: 'scales', sec: 'belly',
      blurb: 'A heavy, wingless dragon that walks on four powerful legs.',
      special: 'A boulder has been shoved aside and the ground is trampled flat. Something very heavy came through on foot.' },
    { key: 'wyvern', name: 'Wyvern', legs: 2, feet: 'claws', wings: 'bat', scales: 'scales', sec: 'wing',
      blurb: 'Two legs, wings for arms, and a barbed, venomous tail.',
      special: 'A long scratch across a rock with a drop of green venom beside it, left by a barbed tail.' },
    { key: 'wyrm', name: 'Wyrm', legs: 0, feet: 'none', wings: 'none', scales: 'scales', sec: 'belly',
      blurb: 'A huge serpent-dragon with no legs and no wings.',
      special: 'An enormous shed skin, thin as paper, stretched between the trees like a fallen banner.' },
    { key: 'hydra', name: 'Hydra', legs: 4, feet: 'claws', wings: 'none', scales: 'scales', sec: 'belly',
      blurb: 'A four-legged beast with many heads on long necks.',
      special: 'One log is covered in bite marks from several mouths at once. This creature has more than one head!' },
    { key: 'cockatrice', name: 'Cockatrice', legs: 2, feet: 'talons', wings: 'bat', scales: 'feathers', sec: 'wing',
      blurb: 'Part rooster, part dragon: a beaked head, bird legs, bat wings and a serpent tail.',
      special: 'A frightened-looking rabbit... made of solid stone, and a strange crowing echoing through the trees.' },
    { key: 'amphiptere', name: 'Amphiptere', legs: 0, feet: 'none', wings: 'bat', scales: 'scales', sec: 'wing',
      blurb: 'A winged serpent with no legs at all.',
      special: 'Coils pressed into the grass, with wing marks on either side. A snake that flies!' },
    { key: 'quetzalcoatl', name: 'Quetzalcoatl', legs: 0, feet: 'none', wings: 'feather', scales: 'feathers', sec: 'plume',
      blurb: 'The feathered serpent: a great snake covered in brilliant plumes.',
      special: 'A sun shape carefully scratched into a flat stone, with one long plume laid in the middle.' },
    { key: 'sea-serpent', name: 'Sea Serpent', legs: 0, feet: 'none', wings: 'fins', scales: 'scales', sec: 'fin',
      blurb: 'A giant serpent of the water with fins and a spiny crest.',
      special: 'A puddle of salt water with seaweed in it, far from any ocean.' },
    { key: 'lindwurm', name: 'Lindwurm', legs: 2, feet: 'claws', wings: 'none', scales: 'scales', sec: 'belly',
      blurb: 'A great serpent with two front legs and no wings.',
      special: 'Rocks are scraped smooth where a long, heavy body dragged itself over them, pulled along by two strong arms.' },
    { key: 'salamander', name: 'Salamander', legs: 4, feet: 'toes', wings: 'none', scales: 'skin', sec: 'spots',
      blurb: 'A fire lizard that is born in flames and loves the heat.',
      special: 'A ring of warm ash with a thin curl of smoke, though nobody has lit a fire here.' },
    { key: 'chinese-dragon', name: 'Chinese Dragon', legs: 4, feet: 'claws', wings: 'magic', scales: 'scales', sec: 'mane',
      blurb: 'A long, wingless serpent-dragon with antlers and whiskers that flies by magic.',
      special: 'A long, silky whisker caught on a branch, and the air smells like a coming rainstorm.' }
  ];
  var COLORS = [
    { key: 'red', name: 'Red', hex: '#b03a2e' }, { key: 'orange', name: 'Orange', hex: '#c8702a' }, { key: 'yellow', name: 'Yellow', hex: '#c9a227' },
    { key: 'green', name: 'Green', hex: '#4f7f3f' }, { key: 'blue', name: 'Blue', hex: '#365f8f' }, { key: 'purple', name: 'Purple', hex: '#64457f' },
    { key: 'black', name: 'Black', hex: '#2b2621' }, { key: 'grey', name: 'Grey', hex: '#85817a' }, { key: 'white', name: 'White', hex: '#f4efe2' }
  ];
  var SIZES = [
    { key: 'small', name: 'Small', length: 'about 5 feet', claw: '2 inches', print: 'about as big as your palm', trail: 'about as wide as your hand', word: 'small, about the size of a big dog' },
    { key: 'medium', name: 'Medium', length: 'about 15 feet', claw: '6 inches', print: 'as big as a dinner plate', trail: 'about as wide as a skateboard', word: 'about as long as a car' },
    { key: 'large', name: 'Large', length: 'about 30 feet', claw: '1 foot', print: 'as big as a car tire', trail: 'as wide as a sidewalk', word: 'about as long as a school bus' },
    { key: 'extra-large', name: 'Extra Large', length: 'about 60 feet', claw: '3 feet', print: 'as big as a kiddie pool', trail: 'as wide as a road', word: 'as long as two school buses' },
    { key: 'titan', name: 'Titan', length: 'about 200 feet', claw: '8 feet', print: 'big enough to lie down in', trail: 'as wide as a river', word: 'as big as a hill. A TITAN!' }
  ];
  var PERSONALITIES = [
    { key: 'calm', name: 'Calm', clue: 'Everything here is neat and peaceful. It rested quietly and moved on without crushing a single flower. A calm creature.' },
    { key: 'playful', name: 'Playful', clue: 'Pinecones are piled into little towers and knocked over, again and again. Something was playing here!' },
    { key: 'aggressive', name: 'Aggressive', clue: 'Small trees are snapped in half and there are deep, angry gouges in the ground. This one has a temper. Be careful!' },
    { key: 'curious', name: 'Curious', clue: 'Stones have been turned over and set back, and a bird\'s nest was gently examined. This creature is curious about everything.' }
  ];
  var NAMES = ['Ashwing', 'Bramble', 'Cinder', 'Duskmaw', 'Ember', 'Fennick', 'Gorrath', 'Hollowscale', 'Ironjaw', 'Jasper', 'Kestrel', 'Lumen',
    'Morrow', 'Nettle', 'Oakhide', 'Pyrrha', 'Quill', 'Rime', 'Sable', 'Thistle', 'Umber', 'Vesper', 'Wendel', 'Yarrow', 'Zephyr', 'Briar', 'Cobalt', 'Flint'];

  function byKey(list, k) { for (var i = 0; i < list.length; i++) if (list[i].key === k) return list[i]; return null; }
  function hash(s) { var h = 2166136261; for (var i = 0; i < s.length; i++) { h ^= s.charCodeAt(i); h = Math.imul(h, 16777619); } return h >>> 0; }
  function rng(seed) { var a = seed >>> 0; return function () { a = (a + 0x6D2B79F5) >>> 0; var t = a; t = Math.imul(t ^ (t >>> 15), t | 1); t ^= t + Math.imul(t ^ (t >>> 7), t | 61); return ((t ^ (t >>> 14)) >>> 0) / 4294967296; }; }

  /* "amphiptere_green_yellow_large_curious.png" (or without the extension) -> dragon */
  function fromCode(code, customName, about, by) {
    code = String(code || '').trim();
    var file = code.split('/').pop(), ext = /\.(png|jpe?g|webp|gif)$/i.test(file);
    var base = file.replace(/\.[a-z0-9]+$/i, '').toLowerCase();
    var p = base.split('_');
    var type = byKey(TYPES, p[0]), body = byKey(COLORS, p[1]), sec = byKey(COLORS, p[2]), size = byKey(SIZES, p[3]), pers = byKey(PERSONALITIES, p[4]);
    if (!type || !body || !sec || !size || !pers) return null;
    var r = rng(hash(base));
    // fill in the name and About text from the library when the caller doesn't have them
    var lib = null;
    for (var li = 0; li < library.length; li++) if (library[li].code.replace(/\.[a-z0-9]+$/i, '') === base) { lib = library[li]; break; }
    if (lib && !customName) customName = lib.name;
    if (lib && !about) about = lib.about;
    if (lib && !by) by = lib.by;
    // a code without a picture (like a baby hatched in the Dragon Lair) uses the library's picture if one exists
    var libImg = lib && !ext && lib.img ? lib.img : '';
    var name = customName || NAMES[Math.floor(r() * NAMES.length)];
    return { code: ext ? file : base, file: ext ? file : '', type: type, body: body, sec: sec, size: size, pers: pers,
      name: name, fullName: name + ' the ' + pers.name + ' ' + type.name, about: about || '', by: by || '', img: ext ? 'art/dragons/' + type.key + '/' + file : libImg };
  }
  function codeFor(type, body, sec, size, pers) { return [type, body, sec, size, pers].join('_'); }

  /* The library: dragons you have pictures for, read from catalog.txt */
  var library = [], problems = [];   /* (declared before fromCode runs at load) */
  function setLibrary(text) {
    library = []; problems = [];
    String(text || '').split(/\r?\n/).forEach(function (line, i) {
      line = line.trim(); if (!line || line.charAt(0) === '#') return;
      var parts = line.split('|'), d = fromCode(parts[0], (parts[1] || '').trim(), (parts[2] || '').trim(), (parts[3] || '').trim());
      if (d && d.file) library.push(d); else problems.push('Line ' + (i + 1) + ': ' + line);
    });
    return library;
  }
  /* A random dragon from the library; if it is empty, random characteristics with no picture */
  function random() {
    if (library.length) return library[Math.floor(Math.random() * library.length)];
    function pk(l) { return l[Math.floor(Math.random() * l.length)].key; }
    return fromCode(codeFor(pk(TYPES), pk(COLORS), pk(COLORS), pk(SIZES), pk(PERSONALITIES)));
  }

  /* ---------- clues that match the creature ---------- */
  function sizeClue(d) {
    var t = d.type, s = d.size;
    if (t.feet === 'claws') return { k: 'Claw marks', t: 'Claw marks gouged into a tree, each one ' + s.claw + ' long. This creature is ' + s.word + '.' };
    if (t.feet === 'talons') return { k: 'Talon print', t: 'A three-toed talon print in the mud, ' + s.print + '. This creature is ' + s.word + '.' };
    if (t.feet === 'toes') return { k: 'Toe prints', t: 'Little splayed toe prints pressed into the ash, each one ' + s.print + '. This creature is ' + s.word + '.' };
    if (t.key === 'sea-serpent') return { k: 'Body track', t: 'A wide path flattened through the reeds at the water\'s edge, ' + s.trail + '. No claw marks at all. This creature is ' + s.word + '.' };
    return { k: 'Body track', t: 'A smooth track pressed through the grass, ' + s.trail + '. No claw marks anywhere, so it has no feet! This creature is ' + s.word + '.' };
  }
  function bodyClue(d) {
    var c = d.body.name.toLowerCase();
    if (d.type.scales === 'feathers') return { k: 'Feather', t: 'A ' + c + ' feather as long as your arm.' };
    if (d.type.scales === 'skin') return { k: 'Shed skin', t: 'A scrap of shed skin, smooth and ' + c + ', still warm to the touch.' };
    return { k: 'Scale', t: 'A ' + c + ' scale, bigger than your hand.' };
  }
  function secClue(d) {
    var c = d.sec.name.toLowerCase(), same = d.sec.key === d.body.key;
    var tail = same ? ' The same color as the rest of it.' : '';
    switch (d.type.sec) {
      case 'wing': return { k: 'Wing scrap', t: 'A torn scrap of wing, thin as leather and colored ' + c + '.' + tail };
      case 'plume': return { k: 'Plume', t: 'A long tail plume with a bright ' + c + ' tip.' + tail };
      case 'fin': return { k: 'Fin', t: 'A broken piece of spiny fin, ' + c + ' along its edge.' + tail };
      case 'mane': return { k: 'Mane', t: 'A tuft of mane caught on a bush, ' + c + ' and soft as silk.' + tail };
      case 'spots': return { k: 'Spots', t: 'A patch of skin left on a rock, covered in ' + c + ' spots.' + tail };
      default: return { k: 'Belly scale', t: 'A smooth belly scale, ' + c + ' and shiny.' + tail };
    }
  }
  function moveClue(d) {
    var k = d.type.key;
    var txt = {
      dragon: 'Four-footed tracks, walking in pairs, that end where it leapt into the air.',
      drake: 'Deep four-footed tracks, pressed hard into the ground. It walks everywhere.',
      wyvern: 'Two-footed tracks, with knuckle marks where its wings touched down like arms.',
      wyrm: 'No footprints at all, only a long winding body trail.',
      hydra: 'Four-footed tracks with long drag marks beside them, from heavy necks swinging low.',
      cockatrice: 'Two-footed bird tracks, like a giant chicken\'s, with a thin tail trail behind.',
      amphiptere: 'No footprints anywhere, just a winding body trail that suddenly stops, as if it flew away.',
      quetzalcoatl: 'No footprints, just a winding trail with bright feathers scattered along it.',
      'sea-serpent': 'No footprints, just a winding trail that slides down into the water.',
      lindwurm: 'Only two footprints, at the front, with a long dragging groove behind them.',
      salamander: 'Four small, splayed feet, like a lizard\'s, scurrying in quick zigzags.',
      'chinese-dragon': 'Four-footed tracks that stop all at once, as if it rose straight up into the sky.'
    }[k];
    return { k: 'Tracks', t: txt };
  }
  function wingClue(d) {
    var w = d.type.wings;
    if (w === 'bat') return { k: 'Wing marks', t: 'Huge wing prints spread across the dirt, leathery and webbed like a bat\'s. It can fly!' };
    if (w === 'feather') return { k: 'Feathers', t: 'Enormous feathers drifting down from the treetops. It has feathered wings!' };
    if (w === 'fins') return { k: 'Fin marks', t: 'No wing marks, but the tall grass by the water is fanned flat, as if by great fins. It swims instead of flying.' };
    if (w === 'magic') return { k: 'No wings', t: 'No wing marks at all, yet the treetops sway with no wind. It flies by magic!' };
    return { k: 'No wings', t: 'No wing marks anywhere. This creature never leaves the ground.' };
  }
  /* The size clue comes first; the rest are shuffled the same way for everyone chasing this dragon */
  function clues(d) {
    var rest = [bodyClue(d), secClue(d), moveClue(d), wingClue(d), { k: 'Strange sign', t: d.type.special }, { k: 'Behavior', t: d.pers.clue }];
    var r = rng(hash(d.code + 'clues'));
    for (var i = rest.length - 1; i > 0; i--) { var j = Math.floor(r() * (i + 1)), x = rest[i]; rest[i] = rest[j]; rest[j] = x; }
    return [sizeClue(d)].concat(rest);
  }
  function extraClue(n) {
    return { k: 'Getting close', t: ['Fresh signs everywhere. You are getting closer!', 'A low rumble, like a far-off snore. It is close.', 'The birds have gone quiet. Something big is near.'][n % 3] };
  }

  /* ---------- picture ---------- */
  function esc(s) { return String(s).replace(/[&<>"']/g, function (c) { return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]; }); }
  function placeholder(d) {
    return '<div class="ph"><div class="phType">' + esc(d.type.name) + '</div><div class="phLine">' + esc(d.size.name) + ' · ' + esc(d.body.name) + ' &amp; ' + esc(d.sec.name) + ' · ' + esc(d.pers.name) + '</div><div class="phNote">Portrait not yet drawn</div>' + (d.by ? '<div class="phNote">Discovered by ' + esc(d.by) + '</div>' : '') + '</div>';
  }
  /* HTML for the dragon's picture; falls back to a lettered card if the image is missing */
  function portrait(d, cls) {
    var ph = placeholder(d);
    if (!d.img) return '<div class="portrait noimg ' + (cls || '') + '">' + ph + '</div>';
    return '<div class="portrait ' + (cls || '') + '"><img src="' + esc(d.img) + '" alt="' + esc(d.fullName) + '" onerror="this.parentNode.classList.add(\'noimg\')">' + ph + '</div>';
  }

  window.Dragons = { TYPES: TYPES, COLORS: COLORS, SIZES: SIZES, PERSONALITIES: PERSONALITIES,
    fromCode: fromCode, codeFor: codeFor, setLibrary: setLibrary, library: function () { return library; }, problems: function () { return problems; },
    random: random, clues: clues, extraClue: extraClue, portrait: portrait };
})();
