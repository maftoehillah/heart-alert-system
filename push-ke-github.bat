@echo off
REM Jalankan SEKALI dari dalam folder ini. Buat repo kosong di GitHub dulu (tanpa README).
cd /d "%~dp0"
set /p URL=Tempel URL repo GitHub (https://github.com/user/nama-repo.git): 

git init
git branch -M main
git add .
git status
echo.
echo Pastikan secrets.h TIDAK ada di daftar di atas. Lanjut? (Ctrl+C untuk batal)
pause
git commit -m "Add Heart Alert System (ESP32 + MAX30102 + Blynk + WhatsApp + Sheets)"
git remote add origin %URL%
git push -u origin main
pause
