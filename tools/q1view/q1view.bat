@echo off
rem q1view: the headset's room in 3D (README.md in this folder). Arguments go to q1view.py, e.g. --fake
python "%~dp0q1view.py" %*
if errorlevel 1 pause
