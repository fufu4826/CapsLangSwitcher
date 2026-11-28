# CapsLangSwitcher

<p align="center"><img src="assets/CapsLangSwitcher.png" width="160" alt="CapsLangSwitcher icon"></p>

โปรแกรมเล็ก ๆ สำหรับ Windows ที่เปลี่ยนปุ่ม `Caps Lock` ให้เป็นปุ่มสลับภาษา

## วิธีใช้

1. ดาวน์โหลด `CapsLangSwitcher.exe` จาก [GitHub Releases](https://github.com/fufu4826/CapsLangSwitcher/releases/latest)
2. ดับเบิลคลิก `CapsLangSwitcher.exe` แล้วกด Yes เมื่อ Windows ขอสิทธิ์ Administrator
3. กดแล้วปล่อย `Caps Lock` เพื่อสลับภาษา

กด `Caps Lock` ค้างแล้วกด `Spacebar` เพื่อเปิด/ปิด Caps Lock จริง โดยคอมโบนี้จะไม่สลับภาษาและไม่พิมพ์ช่องว่าง

เมื่อเปิด Caps Lock ป้ายสถานะจะแสดงค้างจนกว่าจะปิด ถ้าเปิดโปรแกรมเป็นครั้งแรกในบัญชี Windows นั้น จะมีคู่มือสั้น ๆ แสดงวิธีใช้ปุ่มลัดและเมนู Tray

เมื่อสลับภาษา โปรแกรมจะแสดงภาษาใหม่บนหน้าจอชั่วครู่โดยไม่แย่ง focus และไม่ขวางการพิมพ์ ไอคอนใน system tray จะแสดง `EN`, `TH` หรือรหัสภาษาปัจจุบัน ในเกมเต็มจอโปรแกรมจะปิด OSD และใช้ Game-safe mode อัตโนมัติเพื่อไม่รบกวนเมาส์หรือคีย์บอร์ดของเกม

คลิกขวาที่ไอคอนเพื่อเปิดหรือปิดป้ายภาษาบนหน้าจอ และเลือกตำแหน่งค่าเริ่มต้น, มุมซ้ายบน, มุมขวาบน, มุมซ้ายล่าง, กึ่งกลางล่าง หรือมุมขวาล่างได้ เมนูใช้ภาษาไทยเป็นค่าเริ่มต้นและสลับเป็นภาษาอังกฤษได้ โปรแกรมจะจำค่าที่เลือกไว้

ชี้เมาส์ที่ชื่อในเมนู **ธีมโอเวอร์เลย์** เพื่อดูตัวอย่าง แล้วคลิกเพื่อใช้ธีมนั้น เมนูปรับสีตามโหมดแอปของ Windows และใช้ฟอนต์ Prompt เหมือนป้ายภาษา

ต้องรันแบบ Administrator เพื่อให้สลับภาษาได้ในเกม และในโปรแกรมที่เปิดแบบแอดมิน เช่น PowerShell

โปรแกรมจะทำงานอยู่ที่ system tray มุมขวาล่างของ Windows คลิกขวาที่ไอคอนเพื่อเปิด/ปิดการทำงาน, ตั้งให้เปิดพร้อม Windows, เปิดหน้าตั้งค่าภาษา หรือออกจากโปรแกรม เมื่อปิดการทำงาน ปุ่ม `Caps Lock` จะกลับมาทำงานตามปกติ

ถ้าเปิด `Start with Windows` ขณะที่โปรแกรมรันแบบแอดมิน โปรแกรมจะขึ้นเองตอนล็อกอินโดยไม่ต้องกด UAC ทุกครั้ง

ถ้าต้องการลบโปรแกรม ให้คลิกขวาที่ไอคอนแล้วเอาติ๊ก `Start with Windows` ออก จากนั้นเลือก `Exit` และลบไฟล์ `CapsLangSwitcher.exe`

## ต้องมี

- Windows 10 หรือ Windows 11 แบบ x64
- มีภาษาคีย์บอร์ดอย่างน้อย 2 ภาษา เช่น English และ Thai

## Files

- `CapsLangSwitcher.exe` - ไฟล์โปรแกรม ดับเบิลคลิกเพื่อใช้งาน
- `CapsLangSwitcher.cpp` - โปรแกรม C++ ที่ใช้ Win32
- `CapsLangSwitcher.rc` - ไอคอนและธีมที่ฝังใน exe
- `build-native.cmd` - สคริปต์คอมไพล์ C++ บน Windows
- `CapsLangSwitcher.cs` - ซอร์สของรุ่น C# เดิม
- `app.manifest` - Windows manifest
- `assets/CapsLangSwitcher.png` - ไอคอนโปรแกรม
- `README.md` - วิธีใช้
- `LICENSE` - MIT License
- `assets/fonts/OFL.txt` - สัญญาอนุญาตฟอนต์ Prompt

## English

Build the native Windows x64 executable with `build-native.cmd` using Visual Studio Build Tools with C++ and the Windows SDK. The output is `bin\CapsLangSwitcher.exe`.

CapsLangSwitcher is a lightweight Windows tray app that uses `Caps Lock` as a keyboard language switch key.

Double-click `CapsLangSwitcher.exe` and accept the Administrator prompt. Press and release `Caps Lock` to switch languages. Hold `Caps Lock` and press `Spacebar` to toggle real Caps Lock without switching language or typing a space. The non-activating on-screen indicator appears briefly without stealing keyboard focus; it is automatically suppressed for full-screen games, where a game-safe system language switch is used instead. Running as Administrator is required so the switch works in games and elevated windows such as admin PowerShell.
