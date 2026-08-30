const https = require('https');
const fs = require('fs');
const express = require('express');
const app = express();
app.use(express.json());

let dataTerakhir = null;

app.post('/api/deteksi', (req, res) => {
  dataTerakhir = { ...req.body, waktu: new Date().toISOString() };
  console.log('Data masuk:', dataTerakhir);
  res.json({ status: 'ok', received: dataTerakhir });
});

app.get('/api/deteksi', (req, res) => {
  res.json(dataTerakhir || { message: 'Belum ada data masuk' });
});

const options = {
  key: fs.readFileSync('key.pem'),
  cert: fs.readFileSync('cert.pem')
};

https.createServer(options, app).listen(3000, '0.0.0.0', () => {
  console.log('HTTPS server jalan di port 3000');
});