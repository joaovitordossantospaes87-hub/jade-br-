@echo off
cd /d "%~dp0"
echo Juntando as partes da Jade BR 1.2.1...
copy /b "jade-br-1.2.1.img.xz.parte0"+"jade-br-1.2.1.img.xz.parte1"+"jade-br-1.2.1.img.xz.parte2"+"jade-br-1.2.1.img.xz.parte3"+"jade-br-1.2.1.img.xz.parte4"+"jade-br-1.2.1.img.xz.parte5" "jade-br-1.2.1.img.xz" >nul
if errorlevel 1 (
  echo Faltou alguma parte. Deixe todas na mesma pasta deste arquivo.
  pause
  exit /b 1
)
certutil -hashfile "jade-br-1.2.1.img.xz" SHA256 | findstr /i "99a49ee1dfed25cc6c88a36524699153ff9fd8a13af3549ec2652aba52634755" >nul
if errorlevel 1 (echo O arquivo ficou diferente do original. Baixe as partes de novo.) else (echo Pronto! Abra o Rufus e escolha jade-br-1.2.1.img.xz)
pause
