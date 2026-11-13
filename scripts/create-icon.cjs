// Build-only asset generator. Runtime rendering uses Windows system APIs exclusively.
const fs = require('node:fs');
const path = require('node:path');
const sharp = require(process.env.GLASSFLOW_SHARP || 'sharp');
const svg = Buffer.from(`<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256" viewBox="0 0 256 256">
<defs><linearGradient id="bg" x2="1" y2="1"><stop stop-color="#263b52"/><stop offset="1" stop-color="#0b1422"/></linearGradient>
<linearGradient id="flow" x2="1" y2="1"><stop stop-color="#8ce8ff"/><stop offset="1" stop-color="#70e8b3"/></linearGradient></defs>
<rect x="8" y="8" width="240" height="240" rx="66" fill="url(#bg)" stroke="#88c5e3" stroke-opacity=".42" stroke-width="3"/>
<path d="M51 143h30l22-58 33 94 21-67h47" fill="none" stroke="url(#flow)" stroke-width="15" stroke-linecap="round" stroke-linejoin="round"/>
<path d="M48 30h130" stroke="#ecfbff" stroke-opacity=".4" stroke-width="3" stroke-linecap="round"/>
</svg>`);
(async () => {
  const sizes = [16, 24, 32, 48, 64, 128, 256];
  const images = await Promise.all(sizes.map(size => sharp(svg).resize(size, size).png().toBuffer()));
  const header = Buffer.alloc(6 + sizes.length * 16);
  header.writeUInt16LE(1, 2); header.writeUInt16LE(sizes.length, 4);
  let offset = header.length;
  images.forEach((image, index) => {
    const base = 6 + index * 16;
    header[base] = sizes[index] === 256 ? 0 : sizes[index]; header[base + 1] = header[base];
    header.writeUInt16LE(1, base + 4); header.writeUInt16LE(32, base + 6);
    header.writeUInt32LE(image.length, base + 8); header.writeUInt32LE(offset, base + 12);
    offset += image.length;
  });
  fs.writeFileSync(path.join(__dirname, '../resources/app.ico'), Buffer.concat([header, ...images]));
})().catch(error => { console.error(error); process.exitCode = 1; });
