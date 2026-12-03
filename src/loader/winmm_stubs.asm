; Generated System32 winmm.dll x64 MASM lazy-init jump-table proxy stubs
EXTERN g_winmm_procs:QWORD
EXTERN winmm_resolve_slot:PROC

.code
winmm_lazy_dispatch PROC FRAME
    sub rsp, 88h
    .allocstack 88h
    .endprolog
    mov qword ptr [rsp + 20h], rcx
    mov qword ptr [rsp + 28h], rdx
    mov qword ptr [rsp + 30h], r8
    mov qword ptr [rsp + 38h], r9
    movdqa xmmword ptr [rsp + 40h], xmm0
    movdqa xmmword ptr [rsp + 50h], xmm1
    movdqa xmmword ptr [rsp + 60h], xmm2
    movdqa xmmword ptr [rsp + 70h], xmm3

    mov ecx, eax
    call winmm_resolve_slot

    movdqa xmm3, xmmword ptr [rsp + 70h]
    movdqa xmm2, xmmword ptr [rsp + 60h]
    movdqa xmm1, xmmword ptr [rsp + 50h]
    movdqa xmm0, xmmword ptr [rsp + 40h]
    mov r9, qword ptr [rsp + 38h]
    mov r8, qword ptr [rsp + 30h]
    mov rdx, qword ptr [rsp + 28h]
    mov rcx, qword ptr [rsp + 20h]
    add rsp, 88h
    jmp rax
winmm_lazy_dispatch ENDP

PUBLIC proxy_ord_2
proxy_ord_2 PROC
    mov rax, qword ptr [g_winmm_procs + 0]
    test rax, rax
    jz slow_0
    jmp rax
slow_0:
    mov eax, 0
    jmp winmm_lazy_dispatch
proxy_ord_2 ENDP
PUBLIC proxy_mciExecute
proxy_mciExecute PROC
    mov rax, qword ptr [g_winmm_procs + 8]
    test rax, rax
    jz slow_1
    jmp rax
slow_1:
    mov eax, 1
    jmp winmm_lazy_dispatch
proxy_mciExecute ENDP
PUBLIC proxy_CloseDriver
proxy_CloseDriver PROC
    mov rax, qword ptr [g_winmm_procs + 16]
    test rax, rax
    jz slow_2
    jmp rax
slow_2:
    mov eax, 2
    jmp winmm_lazy_dispatch
proxy_CloseDriver ENDP
PUBLIC proxy_DefDriverProc
proxy_DefDriverProc PROC
    mov rax, qword ptr [g_winmm_procs + 24]
    test rax, rax
    jz slow_3
    jmp rax
slow_3:
    mov eax, 3
    jmp winmm_lazy_dispatch
proxy_DefDriverProc ENDP
PUBLIC proxy_DriverCallback
proxy_DriverCallback PROC
    mov rax, qword ptr [g_winmm_procs + 32]
    test rax, rax
    jz slow_4
    jmp rax
slow_4:
    mov eax, 4
    jmp winmm_lazy_dispatch
proxy_DriverCallback ENDP
PUBLIC proxy_DrvGetModuleHandle
proxy_DrvGetModuleHandle PROC
    mov rax, qword ptr [g_winmm_procs + 40]
    test rax, rax
    jz slow_5
    jmp rax
slow_5:
    mov eax, 5
    jmp winmm_lazy_dispatch
proxy_DrvGetModuleHandle ENDP
PUBLIC proxy_GetDriverModuleHandle
proxy_GetDriverModuleHandle PROC
    mov rax, qword ptr [g_winmm_procs + 48]
    test rax, rax
    jz slow_6
    jmp rax
slow_6:
    mov eax, 6
    jmp winmm_lazy_dispatch
proxy_GetDriverModuleHandle ENDP
PUBLIC proxy_OpenDriver
proxy_OpenDriver PROC
    mov rax, qword ptr [g_winmm_procs + 56]
    test rax, rax
    jz slow_7
    jmp rax
slow_7:
    mov eax, 7
    jmp winmm_lazy_dispatch
proxy_OpenDriver ENDP
PUBLIC proxy_PlaySound
proxy_PlaySound PROC
    mov rax, qword ptr [g_winmm_procs + 64]
    test rax, rax
    jz slow_8
    jmp rax
slow_8:
    mov eax, 8
    jmp winmm_lazy_dispatch
proxy_PlaySound ENDP
PUBLIC proxy_PlaySoundA
proxy_PlaySoundA PROC
    mov rax, qword ptr [g_winmm_procs + 72]
    test rax, rax
    jz slow_9
    jmp rax
slow_9:
    mov eax, 9
    jmp winmm_lazy_dispatch
proxy_PlaySoundA ENDP
PUBLIC proxy_PlaySoundW
proxy_PlaySoundW PROC
    mov rax, qword ptr [g_winmm_procs + 80]
    test rax, rax
    jz slow_10
    jmp rax
slow_10:
    mov eax, 10
    jmp winmm_lazy_dispatch
proxy_PlaySoundW ENDP
PUBLIC proxy_SendDriverMessage
proxy_SendDriverMessage PROC
    mov rax, qword ptr [g_winmm_procs + 88]
    test rax, rax
    jz slow_11
    jmp rax
slow_11:
    mov eax, 11
    jmp winmm_lazy_dispatch
proxy_SendDriverMessage ENDP
PUBLIC proxy_WOWAppExit
proxy_WOWAppExit PROC
    mov rax, qword ptr [g_winmm_procs + 96]
    test rax, rax
    jz slow_12
    jmp rax
slow_12:
    mov eax, 12
    jmp winmm_lazy_dispatch
proxy_WOWAppExit ENDP
PUBLIC proxy_auxGetDevCapsA
proxy_auxGetDevCapsA PROC
    mov rax, qword ptr [g_winmm_procs + 104]
    test rax, rax
    jz slow_13
    jmp rax
slow_13:
    mov eax, 13
    jmp winmm_lazy_dispatch
proxy_auxGetDevCapsA ENDP
PUBLIC proxy_auxGetDevCapsW
proxy_auxGetDevCapsW PROC
    mov rax, qword ptr [g_winmm_procs + 112]
    test rax, rax
    jz slow_14
    jmp rax
slow_14:
    mov eax, 14
    jmp winmm_lazy_dispatch
proxy_auxGetDevCapsW ENDP
PUBLIC proxy_auxGetNumDevs
proxy_auxGetNumDevs PROC
    mov rax, qword ptr [g_winmm_procs + 120]
    test rax, rax
    jz slow_15
    jmp rax
slow_15:
    mov eax, 15
    jmp winmm_lazy_dispatch
proxy_auxGetNumDevs ENDP
PUBLIC proxy_auxGetVolume
proxy_auxGetVolume PROC
    mov rax, qword ptr [g_winmm_procs + 128]
    test rax, rax
    jz slow_16
    jmp rax
slow_16:
    mov eax, 16
    jmp winmm_lazy_dispatch
proxy_auxGetVolume ENDP
PUBLIC proxy_auxOutMessage
proxy_auxOutMessage PROC
    mov rax, qword ptr [g_winmm_procs + 136]
    test rax, rax
    jz slow_17
    jmp rax
slow_17:
    mov eax, 17
    jmp winmm_lazy_dispatch
proxy_auxOutMessage ENDP
PUBLIC proxy_auxSetVolume
proxy_auxSetVolume PROC
    mov rax, qword ptr [g_winmm_procs + 144]
    test rax, rax
    jz slow_18
    jmp rax
slow_18:
    mov eax, 18
    jmp winmm_lazy_dispatch
proxy_auxSetVolume ENDP
PUBLIC proxy_joyConfigChanged
proxy_joyConfigChanged PROC
    mov rax, qword ptr [g_winmm_procs + 152]
    test rax, rax
    jz slow_19
    jmp rax
slow_19:
    mov eax, 19
    jmp winmm_lazy_dispatch
proxy_joyConfigChanged ENDP
PUBLIC proxy_joyGetDevCapsA
proxy_joyGetDevCapsA PROC
    mov rax, qword ptr [g_winmm_procs + 160]
    test rax, rax
    jz slow_20
    jmp rax
slow_20:
    mov eax, 20
    jmp winmm_lazy_dispatch
proxy_joyGetDevCapsA ENDP
PUBLIC proxy_joyGetDevCapsW
proxy_joyGetDevCapsW PROC
    mov rax, qword ptr [g_winmm_procs + 168]
    test rax, rax
    jz slow_21
    jmp rax
slow_21:
    mov eax, 21
    jmp winmm_lazy_dispatch
proxy_joyGetDevCapsW ENDP
PUBLIC proxy_joyGetNumDevs
proxy_joyGetNumDevs PROC
    mov rax, qword ptr [g_winmm_procs + 176]
    test rax, rax
    jz slow_22
    jmp rax
slow_22:
    mov eax, 22
    jmp winmm_lazy_dispatch
proxy_joyGetNumDevs ENDP
PUBLIC proxy_joyGetPos
proxy_joyGetPos PROC
    mov rax, qword ptr [g_winmm_procs + 184]
    test rax, rax
    jz slow_23
    jmp rax
slow_23:
    mov eax, 23
    jmp winmm_lazy_dispatch
proxy_joyGetPos ENDP
PUBLIC proxy_joyGetPosEx
proxy_joyGetPosEx PROC
    mov rax, qword ptr [g_winmm_procs + 192]
    test rax, rax
    jz slow_24
    jmp rax
slow_24:
    mov eax, 24
    jmp winmm_lazy_dispatch
proxy_joyGetPosEx ENDP
PUBLIC proxy_joyGetThreshold
proxy_joyGetThreshold PROC
    mov rax, qword ptr [g_winmm_procs + 200]
    test rax, rax
    jz slow_25
    jmp rax
slow_25:
    mov eax, 25
    jmp winmm_lazy_dispatch
proxy_joyGetThreshold ENDP
PUBLIC proxy_joyReleaseCapture
proxy_joyReleaseCapture PROC
    mov rax, qword ptr [g_winmm_procs + 208]
    test rax, rax
    jz slow_26
    jmp rax
slow_26:
    mov eax, 26
    jmp winmm_lazy_dispatch
proxy_joyReleaseCapture ENDP
PUBLIC proxy_joySetCapture
proxy_joySetCapture PROC
    mov rax, qword ptr [g_winmm_procs + 216]
    test rax, rax
    jz slow_27
    jmp rax
slow_27:
    mov eax, 27
    jmp winmm_lazy_dispatch
proxy_joySetCapture ENDP
PUBLIC proxy_joySetThreshold
proxy_joySetThreshold PROC
    mov rax, qword ptr [g_winmm_procs + 224]
    test rax, rax
    jz slow_28
    jmp rax
slow_28:
    mov eax, 28
    jmp winmm_lazy_dispatch
proxy_joySetThreshold ENDP
PUBLIC proxy_mciDriverNotify
proxy_mciDriverNotify PROC
    mov rax, qword ptr [g_winmm_procs + 232]
    test rax, rax
    jz slow_29
    jmp rax
slow_29:
    mov eax, 29
    jmp winmm_lazy_dispatch
proxy_mciDriverNotify ENDP
PUBLIC proxy_mciDriverYield
proxy_mciDriverYield PROC
    mov rax, qword ptr [g_winmm_procs + 240]
    test rax, rax
    jz slow_30
    jmp rax
slow_30:
    mov eax, 30
    jmp winmm_lazy_dispatch
proxy_mciDriverYield ENDP
PUBLIC proxy_mciFreeCommandResource
proxy_mciFreeCommandResource PROC
    mov rax, qword ptr [g_winmm_procs + 248]
    test rax, rax
    jz slow_31
    jmp rax
slow_31:
    mov eax, 31
    jmp winmm_lazy_dispatch
proxy_mciFreeCommandResource ENDP
PUBLIC proxy_mciGetCreatorTask
proxy_mciGetCreatorTask PROC
    mov rax, qword ptr [g_winmm_procs + 256]
    test rax, rax
    jz slow_32
    jmp rax
slow_32:
    mov eax, 32
    jmp winmm_lazy_dispatch
proxy_mciGetCreatorTask ENDP
PUBLIC proxy_mciGetDeviceIDA
proxy_mciGetDeviceIDA PROC
    mov rax, qword ptr [g_winmm_procs + 264]
    test rax, rax
    jz slow_33
    jmp rax
slow_33:
    mov eax, 33
    jmp winmm_lazy_dispatch
proxy_mciGetDeviceIDA ENDP
PUBLIC proxy_mciGetDeviceIDFromElementIDA
proxy_mciGetDeviceIDFromElementIDA PROC
    mov rax, qword ptr [g_winmm_procs + 272]
    test rax, rax
    jz slow_34
    jmp rax
slow_34:
    mov eax, 34
    jmp winmm_lazy_dispatch
proxy_mciGetDeviceIDFromElementIDA ENDP
PUBLIC proxy_mciGetDeviceIDFromElementIDW
proxy_mciGetDeviceIDFromElementIDW PROC
    mov rax, qword ptr [g_winmm_procs + 280]
    test rax, rax
    jz slow_35
    jmp rax
slow_35:
    mov eax, 35
    jmp winmm_lazy_dispatch
proxy_mciGetDeviceIDFromElementIDW ENDP
PUBLIC proxy_mciGetDeviceIDW
proxy_mciGetDeviceIDW PROC
    mov rax, qword ptr [g_winmm_procs + 288]
    test rax, rax
    jz slow_36
    jmp rax
slow_36:
    mov eax, 36
    jmp winmm_lazy_dispatch
proxy_mciGetDeviceIDW ENDP
PUBLIC proxy_mciGetDriverData
proxy_mciGetDriverData PROC
    mov rax, qword ptr [g_winmm_procs + 296]
    test rax, rax
    jz slow_37
    jmp rax
slow_37:
    mov eax, 37
    jmp winmm_lazy_dispatch
proxy_mciGetDriverData ENDP
PUBLIC proxy_mciGetErrorStringA
proxy_mciGetErrorStringA PROC
    mov rax, qword ptr [g_winmm_procs + 304]
    test rax, rax
    jz slow_38
    jmp rax
slow_38:
    mov eax, 38
    jmp winmm_lazy_dispatch
proxy_mciGetErrorStringA ENDP
PUBLIC proxy_mciGetErrorStringW
proxy_mciGetErrorStringW PROC
    mov rax, qword ptr [g_winmm_procs + 312]
    test rax, rax
    jz slow_39
    jmp rax
slow_39:
    mov eax, 39
    jmp winmm_lazy_dispatch
proxy_mciGetErrorStringW ENDP
PUBLIC proxy_mciGetYieldProc
proxy_mciGetYieldProc PROC
    mov rax, qword ptr [g_winmm_procs + 320]
    test rax, rax
    jz slow_40
    jmp rax
slow_40:
    mov eax, 40
    jmp winmm_lazy_dispatch
proxy_mciGetYieldProc ENDP
PUBLIC proxy_mciLoadCommandResource
proxy_mciLoadCommandResource PROC
    mov rax, qword ptr [g_winmm_procs + 328]
    test rax, rax
    jz slow_41
    jmp rax
slow_41:
    mov eax, 41
    jmp winmm_lazy_dispatch
proxy_mciLoadCommandResource ENDP
PUBLIC proxy_mciSendCommandA
proxy_mciSendCommandA PROC
    mov rax, qword ptr [g_winmm_procs + 336]
    test rax, rax
    jz slow_42
    jmp rax
slow_42:
    mov eax, 42
    jmp winmm_lazy_dispatch
proxy_mciSendCommandA ENDP
PUBLIC proxy_mciSendCommandW
proxy_mciSendCommandW PROC
    mov rax, qword ptr [g_winmm_procs + 344]
    test rax, rax
    jz slow_43
    jmp rax
slow_43:
    mov eax, 43
    jmp winmm_lazy_dispatch
proxy_mciSendCommandW ENDP
PUBLIC proxy_mciSendStringA
proxy_mciSendStringA PROC
    mov rax, qword ptr [g_winmm_procs + 352]
    test rax, rax
    jz slow_44
    jmp rax
slow_44:
    mov eax, 44
    jmp winmm_lazy_dispatch
proxy_mciSendStringA ENDP
PUBLIC proxy_mciSendStringW
proxy_mciSendStringW PROC
    mov rax, qword ptr [g_winmm_procs + 360]
    test rax, rax
    jz slow_45
    jmp rax
slow_45:
    mov eax, 45
    jmp winmm_lazy_dispatch
proxy_mciSendStringW ENDP
PUBLIC proxy_mciSetDriverData
proxy_mciSetDriverData PROC
    mov rax, qword ptr [g_winmm_procs + 368]
    test rax, rax
    jz slow_46
    jmp rax
slow_46:
    mov eax, 46
    jmp winmm_lazy_dispatch
proxy_mciSetDriverData ENDP
PUBLIC proxy_mciSetYieldProc
proxy_mciSetYieldProc PROC
    mov rax, qword ptr [g_winmm_procs + 376]
    test rax, rax
    jz slow_47
    jmp rax
slow_47:
    mov eax, 47
    jmp winmm_lazy_dispatch
proxy_mciSetYieldProc ENDP
PUBLIC proxy_midiConnect
proxy_midiConnect PROC
    mov rax, qword ptr [g_winmm_procs + 384]
    test rax, rax
    jz slow_48
    jmp rax
slow_48:
    mov eax, 48
    jmp winmm_lazy_dispatch
proxy_midiConnect ENDP
PUBLIC proxy_midiDisconnect
proxy_midiDisconnect PROC
    mov rax, qword ptr [g_winmm_procs + 392]
    test rax, rax
    jz slow_49
    jmp rax
slow_49:
    mov eax, 49
    jmp winmm_lazy_dispatch
proxy_midiDisconnect ENDP
PUBLIC proxy_midiInAddBuffer
proxy_midiInAddBuffer PROC
    mov rax, qword ptr [g_winmm_procs + 400]
    test rax, rax
    jz slow_50
    jmp rax
slow_50:
    mov eax, 50
    jmp winmm_lazy_dispatch
proxy_midiInAddBuffer ENDP
PUBLIC proxy_midiInClose
proxy_midiInClose PROC
    mov rax, qword ptr [g_winmm_procs + 408]
    test rax, rax
    jz slow_51
    jmp rax
slow_51:
    mov eax, 51
    jmp winmm_lazy_dispatch
proxy_midiInClose ENDP
PUBLIC proxy_midiInGetDevCapsA
proxy_midiInGetDevCapsA PROC
    mov rax, qword ptr [g_winmm_procs + 416]
    test rax, rax
    jz slow_52
    jmp rax
slow_52:
    mov eax, 52
    jmp winmm_lazy_dispatch
proxy_midiInGetDevCapsA ENDP
PUBLIC proxy_midiInGetDevCapsW
proxy_midiInGetDevCapsW PROC
    mov rax, qword ptr [g_winmm_procs + 424]
    test rax, rax
    jz slow_53
    jmp rax
slow_53:
    mov eax, 53
    jmp winmm_lazy_dispatch
proxy_midiInGetDevCapsW ENDP
PUBLIC proxy_midiInGetErrorTextA
proxy_midiInGetErrorTextA PROC
    mov rax, qword ptr [g_winmm_procs + 432]
    test rax, rax
    jz slow_54
    jmp rax
slow_54:
    mov eax, 54
    jmp winmm_lazy_dispatch
proxy_midiInGetErrorTextA ENDP
PUBLIC proxy_midiInGetErrorTextW
proxy_midiInGetErrorTextW PROC
    mov rax, qword ptr [g_winmm_procs + 440]
    test rax, rax
    jz slow_55
    jmp rax
slow_55:
    mov eax, 55
    jmp winmm_lazy_dispatch
proxy_midiInGetErrorTextW ENDP
PUBLIC proxy_midiInGetID
proxy_midiInGetID PROC
    mov rax, qword ptr [g_winmm_procs + 448]
    test rax, rax
    jz slow_56
    jmp rax
slow_56:
    mov eax, 56
    jmp winmm_lazy_dispatch
proxy_midiInGetID ENDP
PUBLIC proxy_midiInGetNumDevs
proxy_midiInGetNumDevs PROC
    mov rax, qword ptr [g_winmm_procs + 456]
    test rax, rax
    jz slow_57
    jmp rax
slow_57:
    mov eax, 57
    jmp winmm_lazy_dispatch
proxy_midiInGetNumDevs ENDP
PUBLIC proxy_midiInMessage
proxy_midiInMessage PROC
    mov rax, qword ptr [g_winmm_procs + 464]
    test rax, rax
    jz slow_58
    jmp rax
slow_58:
    mov eax, 58
    jmp winmm_lazy_dispatch
proxy_midiInMessage ENDP
PUBLIC proxy_midiInOpen
proxy_midiInOpen PROC
    mov rax, qword ptr [g_winmm_procs + 472]
    test rax, rax
    jz slow_59
    jmp rax
slow_59:
    mov eax, 59
    jmp winmm_lazy_dispatch
proxy_midiInOpen ENDP
PUBLIC proxy_midiInPrepareHeader
proxy_midiInPrepareHeader PROC
    mov rax, qword ptr [g_winmm_procs + 480]
    test rax, rax
    jz slow_60
    jmp rax
slow_60:
    mov eax, 60
    jmp winmm_lazy_dispatch
proxy_midiInPrepareHeader ENDP
PUBLIC proxy_midiInReset
proxy_midiInReset PROC
    mov rax, qword ptr [g_winmm_procs + 488]
    test rax, rax
    jz slow_61
    jmp rax
slow_61:
    mov eax, 61
    jmp winmm_lazy_dispatch
proxy_midiInReset ENDP
PUBLIC proxy_midiInStart
proxy_midiInStart PROC
    mov rax, qword ptr [g_winmm_procs + 496]
    test rax, rax
    jz slow_62
    jmp rax
slow_62:
    mov eax, 62
    jmp winmm_lazy_dispatch
proxy_midiInStart ENDP
PUBLIC proxy_midiInStop
proxy_midiInStop PROC
    mov rax, qword ptr [g_winmm_procs + 504]
    test rax, rax
    jz slow_63
    jmp rax
slow_63:
    mov eax, 63
    jmp winmm_lazy_dispatch
proxy_midiInStop ENDP
PUBLIC proxy_midiInUnprepareHeader
proxy_midiInUnprepareHeader PROC
    mov rax, qword ptr [g_winmm_procs + 512]
    test rax, rax
    jz slow_64
    jmp rax
slow_64:
    mov eax, 64
    jmp winmm_lazy_dispatch
proxy_midiInUnprepareHeader ENDP
PUBLIC proxy_midiOutCacheDrumPatches
proxy_midiOutCacheDrumPatches PROC
    mov rax, qword ptr [g_winmm_procs + 520]
    test rax, rax
    jz slow_65
    jmp rax
slow_65:
    mov eax, 65
    jmp winmm_lazy_dispatch
proxy_midiOutCacheDrumPatches ENDP
PUBLIC proxy_midiOutCachePatches
proxy_midiOutCachePatches PROC
    mov rax, qword ptr [g_winmm_procs + 528]
    test rax, rax
    jz slow_66
    jmp rax
slow_66:
    mov eax, 66
    jmp winmm_lazy_dispatch
proxy_midiOutCachePatches ENDP
PUBLIC proxy_midiOutClose
proxy_midiOutClose PROC
    mov rax, qword ptr [g_winmm_procs + 536]
    test rax, rax
    jz slow_67
    jmp rax
slow_67:
    mov eax, 67
    jmp winmm_lazy_dispatch
proxy_midiOutClose ENDP
PUBLIC proxy_midiOutGetDevCapsA
proxy_midiOutGetDevCapsA PROC
    mov rax, qword ptr [g_winmm_procs + 544]
    test rax, rax
    jz slow_68
    jmp rax
slow_68:
    mov eax, 68
    jmp winmm_lazy_dispatch
proxy_midiOutGetDevCapsA ENDP
PUBLIC proxy_midiOutGetDevCapsW
proxy_midiOutGetDevCapsW PROC
    mov rax, qword ptr [g_winmm_procs + 552]
    test rax, rax
    jz slow_69
    jmp rax
slow_69:
    mov eax, 69
    jmp winmm_lazy_dispatch
proxy_midiOutGetDevCapsW ENDP
PUBLIC proxy_midiOutGetErrorTextA
proxy_midiOutGetErrorTextA PROC
    mov rax, qword ptr [g_winmm_procs + 560]
    test rax, rax
    jz slow_70
    jmp rax
slow_70:
    mov eax, 70
    jmp winmm_lazy_dispatch
proxy_midiOutGetErrorTextA ENDP
PUBLIC proxy_midiOutGetErrorTextW
proxy_midiOutGetErrorTextW PROC
    mov rax, qword ptr [g_winmm_procs + 568]
    test rax, rax
    jz slow_71
    jmp rax
slow_71:
    mov eax, 71
    jmp winmm_lazy_dispatch
proxy_midiOutGetErrorTextW ENDP
PUBLIC proxy_midiOutGetID
proxy_midiOutGetID PROC
    mov rax, qword ptr [g_winmm_procs + 576]
    test rax, rax
    jz slow_72
    jmp rax
slow_72:
    mov eax, 72
    jmp winmm_lazy_dispatch
proxy_midiOutGetID ENDP
PUBLIC proxy_midiOutGetNumDevs
proxy_midiOutGetNumDevs PROC
    mov rax, qword ptr [g_winmm_procs + 584]
    test rax, rax
    jz slow_73
    jmp rax
slow_73:
    mov eax, 73
    jmp winmm_lazy_dispatch
proxy_midiOutGetNumDevs ENDP
PUBLIC proxy_midiOutGetVolume
proxy_midiOutGetVolume PROC
    mov rax, qword ptr [g_winmm_procs + 592]
    test rax, rax
    jz slow_74
    jmp rax
slow_74:
    mov eax, 74
    jmp winmm_lazy_dispatch
proxy_midiOutGetVolume ENDP
PUBLIC proxy_midiOutLongMsg
proxy_midiOutLongMsg PROC
    mov rax, qword ptr [g_winmm_procs + 600]
    test rax, rax
    jz slow_75
    jmp rax
slow_75:
    mov eax, 75
    jmp winmm_lazy_dispatch
proxy_midiOutLongMsg ENDP
PUBLIC proxy_midiOutMessage
proxy_midiOutMessage PROC
    mov rax, qword ptr [g_winmm_procs + 608]
    test rax, rax
    jz slow_76
    jmp rax
slow_76:
    mov eax, 76
    jmp winmm_lazy_dispatch
proxy_midiOutMessage ENDP
PUBLIC proxy_midiOutOpen
proxy_midiOutOpen PROC
    mov rax, qword ptr [g_winmm_procs + 616]
    test rax, rax
    jz slow_77
    jmp rax
slow_77:
    mov eax, 77
    jmp winmm_lazy_dispatch
proxy_midiOutOpen ENDP
PUBLIC proxy_midiOutPrepareHeader
proxy_midiOutPrepareHeader PROC
    mov rax, qword ptr [g_winmm_procs + 624]
    test rax, rax
    jz slow_78
    jmp rax
slow_78:
    mov eax, 78
    jmp winmm_lazy_dispatch
proxy_midiOutPrepareHeader ENDP
PUBLIC proxy_midiOutReset
proxy_midiOutReset PROC
    mov rax, qword ptr [g_winmm_procs + 632]
    test rax, rax
    jz slow_79
    jmp rax
slow_79:
    mov eax, 79
    jmp winmm_lazy_dispatch
proxy_midiOutReset ENDP
PUBLIC proxy_midiOutSetVolume
proxy_midiOutSetVolume PROC
    mov rax, qword ptr [g_winmm_procs + 640]
    test rax, rax
    jz slow_80
    jmp rax
slow_80:
    mov eax, 80
    jmp winmm_lazy_dispatch
proxy_midiOutSetVolume ENDP
PUBLIC proxy_midiOutShortMsg
proxy_midiOutShortMsg PROC
    mov rax, qword ptr [g_winmm_procs + 648]
    test rax, rax
    jz slow_81
    jmp rax
slow_81:
    mov eax, 81
    jmp winmm_lazy_dispatch
proxy_midiOutShortMsg ENDP
PUBLIC proxy_midiOutUnprepareHeader
proxy_midiOutUnprepareHeader PROC
    mov rax, qword ptr [g_winmm_procs + 656]
    test rax, rax
    jz slow_82
    jmp rax
slow_82:
    mov eax, 82
    jmp winmm_lazy_dispatch
proxy_midiOutUnprepareHeader ENDP
PUBLIC proxy_midiStreamClose
proxy_midiStreamClose PROC
    mov rax, qword ptr [g_winmm_procs + 664]
    test rax, rax
    jz slow_83
    jmp rax
slow_83:
    mov eax, 83
    jmp winmm_lazy_dispatch
proxy_midiStreamClose ENDP
PUBLIC proxy_midiStreamOpen
proxy_midiStreamOpen PROC
    mov rax, qword ptr [g_winmm_procs + 672]
    test rax, rax
    jz slow_84
    jmp rax
slow_84:
    mov eax, 84
    jmp winmm_lazy_dispatch
proxy_midiStreamOpen ENDP
PUBLIC proxy_midiStreamOut
proxy_midiStreamOut PROC
    mov rax, qword ptr [g_winmm_procs + 680]
    test rax, rax
    jz slow_85
    jmp rax
slow_85:
    mov eax, 85
    jmp winmm_lazy_dispatch
proxy_midiStreamOut ENDP
PUBLIC proxy_midiStreamPause
proxy_midiStreamPause PROC
    mov rax, qword ptr [g_winmm_procs + 688]
    test rax, rax
    jz slow_86
    jmp rax
slow_86:
    mov eax, 86
    jmp winmm_lazy_dispatch
proxy_midiStreamPause ENDP
PUBLIC proxy_midiStreamPosition
proxy_midiStreamPosition PROC
    mov rax, qword ptr [g_winmm_procs + 696]
    test rax, rax
    jz slow_87
    jmp rax
slow_87:
    mov eax, 87
    jmp winmm_lazy_dispatch
proxy_midiStreamPosition ENDP
PUBLIC proxy_midiStreamProperty
proxy_midiStreamProperty PROC
    mov rax, qword ptr [g_winmm_procs + 704]
    test rax, rax
    jz slow_88
    jmp rax
slow_88:
    mov eax, 88
    jmp winmm_lazy_dispatch
proxy_midiStreamProperty ENDP
PUBLIC proxy_midiStreamRestart
proxy_midiStreamRestart PROC
    mov rax, qword ptr [g_winmm_procs + 712]
    test rax, rax
    jz slow_89
    jmp rax
slow_89:
    mov eax, 89
    jmp winmm_lazy_dispatch
proxy_midiStreamRestart ENDP
PUBLIC proxy_midiStreamStop
proxy_midiStreamStop PROC
    mov rax, qword ptr [g_winmm_procs + 720]
    test rax, rax
    jz slow_90
    jmp rax
slow_90:
    mov eax, 90
    jmp winmm_lazy_dispatch
proxy_midiStreamStop ENDP
PUBLIC proxy_mixerClose
proxy_mixerClose PROC
    mov rax, qword ptr [g_winmm_procs + 728]
    test rax, rax
    jz slow_91
    jmp rax
slow_91:
    mov eax, 91
    jmp winmm_lazy_dispatch
proxy_mixerClose ENDP
PUBLIC proxy_mixerGetControlDetailsA
proxy_mixerGetControlDetailsA PROC
    mov rax, qword ptr [g_winmm_procs + 736]
    test rax, rax
    jz slow_92
    jmp rax
slow_92:
    mov eax, 92
    jmp winmm_lazy_dispatch
proxy_mixerGetControlDetailsA ENDP
PUBLIC proxy_mixerGetControlDetailsW
proxy_mixerGetControlDetailsW PROC
    mov rax, qword ptr [g_winmm_procs + 744]
    test rax, rax
    jz slow_93
    jmp rax
slow_93:
    mov eax, 93
    jmp winmm_lazy_dispatch
proxy_mixerGetControlDetailsW ENDP
PUBLIC proxy_mixerGetDevCapsA
proxy_mixerGetDevCapsA PROC
    mov rax, qword ptr [g_winmm_procs + 752]
    test rax, rax
    jz slow_94
    jmp rax
slow_94:
    mov eax, 94
    jmp winmm_lazy_dispatch
proxy_mixerGetDevCapsA ENDP
PUBLIC proxy_mixerGetDevCapsW
proxy_mixerGetDevCapsW PROC
    mov rax, qword ptr [g_winmm_procs + 760]
    test rax, rax
    jz slow_95
    jmp rax
slow_95:
    mov eax, 95
    jmp winmm_lazy_dispatch
proxy_mixerGetDevCapsW ENDP
PUBLIC proxy_mixerGetID
proxy_mixerGetID PROC
    mov rax, qword ptr [g_winmm_procs + 768]
    test rax, rax
    jz slow_96
    jmp rax
slow_96:
    mov eax, 96
    jmp winmm_lazy_dispatch
proxy_mixerGetID ENDP
PUBLIC proxy_mixerGetLineControlsA
proxy_mixerGetLineControlsA PROC
    mov rax, qword ptr [g_winmm_procs + 776]
    test rax, rax
    jz slow_97
    jmp rax
slow_97:
    mov eax, 97
    jmp winmm_lazy_dispatch
proxy_mixerGetLineControlsA ENDP
PUBLIC proxy_mixerGetLineControlsW
proxy_mixerGetLineControlsW PROC
    mov rax, qword ptr [g_winmm_procs + 784]
    test rax, rax
    jz slow_98
    jmp rax
slow_98:
    mov eax, 98
    jmp winmm_lazy_dispatch
proxy_mixerGetLineControlsW ENDP
PUBLIC proxy_mixerGetLineInfoA
proxy_mixerGetLineInfoA PROC
    mov rax, qword ptr [g_winmm_procs + 792]
    test rax, rax
    jz slow_99
    jmp rax
slow_99:
    mov eax, 99
    jmp winmm_lazy_dispatch
proxy_mixerGetLineInfoA ENDP
PUBLIC proxy_mixerGetLineInfoW
proxy_mixerGetLineInfoW PROC
    mov rax, qword ptr [g_winmm_procs + 800]
    test rax, rax
    jz slow_100
    jmp rax
slow_100:
    mov eax, 100
    jmp winmm_lazy_dispatch
proxy_mixerGetLineInfoW ENDP
PUBLIC proxy_mixerGetNumDevs
proxy_mixerGetNumDevs PROC
    mov rax, qword ptr [g_winmm_procs + 808]
    test rax, rax
    jz slow_101
    jmp rax
slow_101:
    mov eax, 101
    jmp winmm_lazy_dispatch
proxy_mixerGetNumDevs ENDP
PUBLIC proxy_mixerMessage
proxy_mixerMessage PROC
    mov rax, qword ptr [g_winmm_procs + 816]
    test rax, rax
    jz slow_102
    jmp rax
slow_102:
    mov eax, 102
    jmp winmm_lazy_dispatch
proxy_mixerMessage ENDP
PUBLIC proxy_mixerOpen
proxy_mixerOpen PROC
    mov rax, qword ptr [g_winmm_procs + 824]
    test rax, rax
    jz slow_103
    jmp rax
slow_103:
    mov eax, 103
    jmp winmm_lazy_dispatch
proxy_mixerOpen ENDP
PUBLIC proxy_mixerSetControlDetails
proxy_mixerSetControlDetails PROC
    mov rax, qword ptr [g_winmm_procs + 832]
    test rax, rax
    jz slow_104
    jmp rax
slow_104:
    mov eax, 104
    jmp winmm_lazy_dispatch
proxy_mixerSetControlDetails ENDP
PUBLIC proxy_mmDrvInstall
proxy_mmDrvInstall PROC
    mov rax, qword ptr [g_winmm_procs + 840]
    test rax, rax
    jz slow_105
    jmp rax
slow_105:
    mov eax, 105
    jmp winmm_lazy_dispatch
proxy_mmDrvInstall ENDP
PUBLIC proxy_mmGetCurrentTask
proxy_mmGetCurrentTask PROC
    mov rax, qword ptr [g_winmm_procs + 848]
    test rax, rax
    jz slow_106
    jmp rax
slow_106:
    mov eax, 106
    jmp winmm_lazy_dispatch
proxy_mmGetCurrentTask ENDP
PUBLIC proxy_mmTaskBlock
proxy_mmTaskBlock PROC
    mov rax, qword ptr [g_winmm_procs + 856]
    test rax, rax
    jz slow_107
    jmp rax
slow_107:
    mov eax, 107
    jmp winmm_lazy_dispatch
proxy_mmTaskBlock ENDP
PUBLIC proxy_mmTaskCreate
proxy_mmTaskCreate PROC
    mov rax, qword ptr [g_winmm_procs + 864]
    test rax, rax
    jz slow_108
    jmp rax
slow_108:
    mov eax, 108
    jmp winmm_lazy_dispatch
proxy_mmTaskCreate ENDP
PUBLIC proxy_mmTaskSignal
proxy_mmTaskSignal PROC
    mov rax, qword ptr [g_winmm_procs + 872]
    test rax, rax
    jz slow_109
    jmp rax
slow_109:
    mov eax, 109
    jmp winmm_lazy_dispatch
proxy_mmTaskSignal ENDP
PUBLIC proxy_mmTaskYield
proxy_mmTaskYield PROC
    mov rax, qword ptr [g_winmm_procs + 880]
    test rax, rax
    jz slow_110
    jmp rax
slow_110:
    mov eax, 110
    jmp winmm_lazy_dispatch
proxy_mmTaskYield ENDP
PUBLIC proxy_mmioAdvance
proxy_mmioAdvance PROC
    mov rax, qword ptr [g_winmm_procs + 888]
    test rax, rax
    jz slow_111
    jmp rax
slow_111:
    mov eax, 111
    jmp winmm_lazy_dispatch
proxy_mmioAdvance ENDP
PUBLIC proxy_mmioAscend
proxy_mmioAscend PROC
    mov rax, qword ptr [g_winmm_procs + 896]
    test rax, rax
    jz slow_112
    jmp rax
slow_112:
    mov eax, 112
    jmp winmm_lazy_dispatch
proxy_mmioAscend ENDP
PUBLIC proxy_mmioClose
proxy_mmioClose PROC
    mov rax, qword ptr [g_winmm_procs + 904]
    test rax, rax
    jz slow_113
    jmp rax
slow_113:
    mov eax, 113
    jmp winmm_lazy_dispatch
proxy_mmioClose ENDP
PUBLIC proxy_mmioCreateChunk
proxy_mmioCreateChunk PROC
    mov rax, qword ptr [g_winmm_procs + 912]
    test rax, rax
    jz slow_114
    jmp rax
slow_114:
    mov eax, 114
    jmp winmm_lazy_dispatch
proxy_mmioCreateChunk ENDP
PUBLIC proxy_mmioDescend
proxy_mmioDescend PROC
    mov rax, qword ptr [g_winmm_procs + 920]
    test rax, rax
    jz slow_115
    jmp rax
slow_115:
    mov eax, 115
    jmp winmm_lazy_dispatch
proxy_mmioDescend ENDP
PUBLIC proxy_mmioFlush
proxy_mmioFlush PROC
    mov rax, qword ptr [g_winmm_procs + 928]
    test rax, rax
    jz slow_116
    jmp rax
slow_116:
    mov eax, 116
    jmp winmm_lazy_dispatch
proxy_mmioFlush ENDP
PUBLIC proxy_mmioGetInfo
proxy_mmioGetInfo PROC
    mov rax, qword ptr [g_winmm_procs + 936]
    test rax, rax
    jz slow_117
    jmp rax
slow_117:
    mov eax, 117
    jmp winmm_lazy_dispatch
proxy_mmioGetInfo ENDP
PUBLIC proxy_mmioInstallIOProcA
proxy_mmioInstallIOProcA PROC
    mov rax, qword ptr [g_winmm_procs + 944]
    test rax, rax
    jz slow_118
    jmp rax
slow_118:
    mov eax, 118
    jmp winmm_lazy_dispatch
proxy_mmioInstallIOProcA ENDP
PUBLIC proxy_mmioInstallIOProcW
proxy_mmioInstallIOProcW PROC
    mov rax, qword ptr [g_winmm_procs + 952]
    test rax, rax
    jz slow_119
    jmp rax
slow_119:
    mov eax, 119
    jmp winmm_lazy_dispatch
proxy_mmioInstallIOProcW ENDP
PUBLIC proxy_mmioOpenA
proxy_mmioOpenA PROC
    mov rax, qword ptr [g_winmm_procs + 960]
    test rax, rax
    jz slow_120
    jmp rax
slow_120:
    mov eax, 120
    jmp winmm_lazy_dispatch
proxy_mmioOpenA ENDP
PUBLIC proxy_mmioOpenW
proxy_mmioOpenW PROC
    mov rax, qword ptr [g_winmm_procs + 968]
    test rax, rax
    jz slow_121
    jmp rax
slow_121:
    mov eax, 121
    jmp winmm_lazy_dispatch
proxy_mmioOpenW ENDP
PUBLIC proxy_mmioRead
proxy_mmioRead PROC
    mov rax, qword ptr [g_winmm_procs + 976]
    test rax, rax
    jz slow_122
    jmp rax
slow_122:
    mov eax, 122
    jmp winmm_lazy_dispatch
proxy_mmioRead ENDP
PUBLIC proxy_mmioRenameA
proxy_mmioRenameA PROC
    mov rax, qword ptr [g_winmm_procs + 984]
    test rax, rax
    jz slow_123
    jmp rax
slow_123:
    mov eax, 123
    jmp winmm_lazy_dispatch
proxy_mmioRenameA ENDP
PUBLIC proxy_mmioRenameW
proxy_mmioRenameW PROC
    mov rax, qword ptr [g_winmm_procs + 992]
    test rax, rax
    jz slow_124
    jmp rax
slow_124:
    mov eax, 124
    jmp winmm_lazy_dispatch
proxy_mmioRenameW ENDP
PUBLIC proxy_mmioSeek
proxy_mmioSeek PROC
    mov rax, qword ptr [g_winmm_procs + 1000]
    test rax, rax
    jz slow_125
    jmp rax
slow_125:
    mov eax, 125
    jmp winmm_lazy_dispatch
proxy_mmioSeek ENDP
PUBLIC proxy_mmioSendMessage
proxy_mmioSendMessage PROC
    mov rax, qword ptr [g_winmm_procs + 1008]
    test rax, rax
    jz slow_126
    jmp rax
slow_126:
    mov eax, 126
    jmp winmm_lazy_dispatch
proxy_mmioSendMessage ENDP
PUBLIC proxy_mmioSetBuffer
proxy_mmioSetBuffer PROC
    mov rax, qword ptr [g_winmm_procs + 1016]
    test rax, rax
    jz slow_127
    jmp rax
slow_127:
    mov eax, 127
    jmp winmm_lazy_dispatch
proxy_mmioSetBuffer ENDP
PUBLIC proxy_mmioSetInfo
proxy_mmioSetInfo PROC
    mov rax, qword ptr [g_winmm_procs + 1024]
    test rax, rax
    jz slow_128
    jmp rax
slow_128:
    mov eax, 128
    jmp winmm_lazy_dispatch
proxy_mmioSetInfo ENDP
PUBLIC proxy_mmioStringToFOURCCA
proxy_mmioStringToFOURCCA PROC
    mov rax, qword ptr [g_winmm_procs + 1032]
    test rax, rax
    jz slow_129
    jmp rax
slow_129:
    mov eax, 129
    jmp winmm_lazy_dispatch
proxy_mmioStringToFOURCCA ENDP
PUBLIC proxy_mmioStringToFOURCCW
proxy_mmioStringToFOURCCW PROC
    mov rax, qword ptr [g_winmm_procs + 1040]
    test rax, rax
    jz slow_130
    jmp rax
slow_130:
    mov eax, 130
    jmp winmm_lazy_dispatch
proxy_mmioStringToFOURCCW ENDP
PUBLIC proxy_mmioWrite
proxy_mmioWrite PROC
    mov rax, qword ptr [g_winmm_procs + 1048]
    test rax, rax
    jz slow_131
    jmp rax
slow_131:
    mov eax, 131
    jmp winmm_lazy_dispatch
proxy_mmioWrite ENDP
PUBLIC proxy_mmsystemGetVersion
proxy_mmsystemGetVersion PROC
    mov rax, qword ptr [g_winmm_procs + 1056]
    test rax, rax
    jz slow_132
    jmp rax
slow_132:
    mov eax, 132
    jmp winmm_lazy_dispatch
proxy_mmsystemGetVersion ENDP
PUBLIC proxy_sndPlaySoundA
proxy_sndPlaySoundA PROC
    mov rax, qword ptr [g_winmm_procs + 1064]
    test rax, rax
    jz slow_133
    jmp rax
slow_133:
    mov eax, 133
    jmp winmm_lazy_dispatch
proxy_sndPlaySoundA ENDP
PUBLIC proxy_sndPlaySoundW
proxy_sndPlaySoundW PROC
    mov rax, qword ptr [g_winmm_procs + 1072]
    test rax, rax
    jz slow_134
    jmp rax
slow_134:
    mov eax, 134
    jmp winmm_lazy_dispatch
proxy_sndPlaySoundW ENDP
PUBLIC proxy_timeBeginPeriod
proxy_timeBeginPeriod PROC
    mov rax, qword ptr [g_winmm_procs + 1080]
    test rax, rax
    jz slow_135
    jmp rax
slow_135:
    mov eax, 135
    jmp winmm_lazy_dispatch
proxy_timeBeginPeriod ENDP
PUBLIC proxy_timeEndPeriod
proxy_timeEndPeriod PROC
    mov rax, qword ptr [g_winmm_procs + 1088]
    test rax, rax
    jz slow_136
    jmp rax
slow_136:
    mov eax, 136
    jmp winmm_lazy_dispatch
proxy_timeEndPeriod ENDP
PUBLIC proxy_timeGetDevCaps
proxy_timeGetDevCaps PROC
    mov rax, qword ptr [g_winmm_procs + 1096]
    test rax, rax
    jz slow_137
    jmp rax
slow_137:
    mov eax, 137
    jmp winmm_lazy_dispatch
proxy_timeGetDevCaps ENDP
PUBLIC proxy_timeGetSystemTime
proxy_timeGetSystemTime PROC
    mov rax, qword ptr [g_winmm_procs + 1104]
    test rax, rax
    jz slow_138
    jmp rax
slow_138:
    mov eax, 138
    jmp winmm_lazy_dispatch
proxy_timeGetSystemTime ENDP
PUBLIC proxy_timeGetTime
proxy_timeGetTime PROC
    mov rax, qword ptr [g_winmm_procs + 1112]
    test rax, rax
    jz slow_139
    jmp rax
slow_139:
    mov eax, 139
    jmp winmm_lazy_dispatch
proxy_timeGetTime ENDP
PUBLIC proxy_timeKillEvent
proxy_timeKillEvent PROC
    mov rax, qword ptr [g_winmm_procs + 1120]
    test rax, rax
    jz slow_140
    jmp rax
slow_140:
    mov eax, 140
    jmp winmm_lazy_dispatch
proxy_timeKillEvent ENDP
PUBLIC proxy_timeSetEvent
proxy_timeSetEvent PROC
    mov rax, qword ptr [g_winmm_procs + 1128]
    test rax, rax
    jz slow_141
    jmp rax
slow_141:
    mov eax, 141
    jmp winmm_lazy_dispatch
proxy_timeSetEvent ENDP
PUBLIC proxy_waveInAddBuffer
proxy_waveInAddBuffer PROC
    mov rax, qword ptr [g_winmm_procs + 1136]
    test rax, rax
    jz slow_142
    jmp rax
slow_142:
    mov eax, 142
    jmp winmm_lazy_dispatch
proxy_waveInAddBuffer ENDP
PUBLIC proxy_waveInClose
proxy_waveInClose PROC
    mov rax, qword ptr [g_winmm_procs + 1144]
    test rax, rax
    jz slow_143
    jmp rax
slow_143:
    mov eax, 143
    jmp winmm_lazy_dispatch
proxy_waveInClose ENDP
PUBLIC proxy_waveInGetDevCapsA
proxy_waveInGetDevCapsA PROC
    mov rax, qword ptr [g_winmm_procs + 1152]
    test rax, rax
    jz slow_144
    jmp rax
slow_144:
    mov eax, 144
    jmp winmm_lazy_dispatch
proxy_waveInGetDevCapsA ENDP
PUBLIC proxy_waveInGetDevCapsW
proxy_waveInGetDevCapsW PROC
    mov rax, qword ptr [g_winmm_procs + 1160]
    test rax, rax
    jz slow_145
    jmp rax
slow_145:
    mov eax, 145
    jmp winmm_lazy_dispatch
proxy_waveInGetDevCapsW ENDP
PUBLIC proxy_waveInGetErrorTextA
proxy_waveInGetErrorTextA PROC
    mov rax, qword ptr [g_winmm_procs + 1168]
    test rax, rax
    jz slow_146
    jmp rax
slow_146:
    mov eax, 146
    jmp winmm_lazy_dispatch
proxy_waveInGetErrorTextA ENDP
PUBLIC proxy_waveInGetErrorTextW
proxy_waveInGetErrorTextW PROC
    mov rax, qword ptr [g_winmm_procs + 1176]
    test rax, rax
    jz slow_147
    jmp rax
slow_147:
    mov eax, 147
    jmp winmm_lazy_dispatch
proxy_waveInGetErrorTextW ENDP
PUBLIC proxy_waveInGetID
proxy_waveInGetID PROC
    mov rax, qword ptr [g_winmm_procs + 1184]
    test rax, rax
    jz slow_148
    jmp rax
slow_148:
    mov eax, 148
    jmp winmm_lazy_dispatch
proxy_waveInGetID ENDP
PUBLIC proxy_waveInGetNumDevs
proxy_waveInGetNumDevs PROC
    mov rax, qword ptr [g_winmm_procs + 1192]
    test rax, rax
    jz slow_149
    jmp rax
slow_149:
    mov eax, 149
    jmp winmm_lazy_dispatch
proxy_waveInGetNumDevs ENDP
PUBLIC proxy_waveInGetPosition
proxy_waveInGetPosition PROC
    mov rax, qword ptr [g_winmm_procs + 1200]
    test rax, rax
    jz slow_150
    jmp rax
slow_150:
    mov eax, 150
    jmp winmm_lazy_dispatch
proxy_waveInGetPosition ENDP
PUBLIC proxy_waveInMessage
proxy_waveInMessage PROC
    mov rax, qword ptr [g_winmm_procs + 1208]
    test rax, rax
    jz slow_151
    jmp rax
slow_151:
    mov eax, 151
    jmp winmm_lazy_dispatch
proxy_waveInMessage ENDP
PUBLIC proxy_waveInOpen
proxy_waveInOpen PROC
    mov rax, qword ptr [g_winmm_procs + 1216]
    test rax, rax
    jz slow_152
    jmp rax
slow_152:
    mov eax, 152
    jmp winmm_lazy_dispatch
proxy_waveInOpen ENDP
PUBLIC proxy_waveInPrepareHeader
proxy_waveInPrepareHeader PROC
    mov rax, qword ptr [g_winmm_procs + 1224]
    test rax, rax
    jz slow_153
    jmp rax
slow_153:
    mov eax, 153
    jmp winmm_lazy_dispatch
proxy_waveInPrepareHeader ENDP
PUBLIC proxy_waveInReset
proxy_waveInReset PROC
    mov rax, qword ptr [g_winmm_procs + 1232]
    test rax, rax
    jz slow_154
    jmp rax
slow_154:
    mov eax, 154
    jmp winmm_lazy_dispatch
proxy_waveInReset ENDP
PUBLIC proxy_waveInStart
proxy_waveInStart PROC
    mov rax, qword ptr [g_winmm_procs + 1240]
    test rax, rax
    jz slow_155
    jmp rax
slow_155:
    mov eax, 155
    jmp winmm_lazy_dispatch
proxy_waveInStart ENDP
PUBLIC proxy_waveInStop
proxy_waveInStop PROC
    mov rax, qword ptr [g_winmm_procs + 1248]
    test rax, rax
    jz slow_156
    jmp rax
slow_156:
    mov eax, 156
    jmp winmm_lazy_dispatch
proxy_waveInStop ENDP
PUBLIC proxy_waveInUnprepareHeader
proxy_waveInUnprepareHeader PROC
    mov rax, qword ptr [g_winmm_procs + 1256]
    test rax, rax
    jz slow_157
    jmp rax
slow_157:
    mov eax, 157
    jmp winmm_lazy_dispatch
proxy_waveInUnprepareHeader ENDP
PUBLIC proxy_waveOutBreakLoop
proxy_waveOutBreakLoop PROC
    mov rax, qword ptr [g_winmm_procs + 1264]
    test rax, rax
    jz slow_158
    jmp rax
slow_158:
    mov eax, 158
    jmp winmm_lazy_dispatch
proxy_waveOutBreakLoop ENDP
PUBLIC proxy_waveOutClose
proxy_waveOutClose PROC
    mov rax, qword ptr [g_winmm_procs + 1272]
    test rax, rax
    jz slow_159
    jmp rax
slow_159:
    mov eax, 159
    jmp winmm_lazy_dispatch
proxy_waveOutClose ENDP
PUBLIC proxy_waveOutGetDevCapsA
proxy_waveOutGetDevCapsA PROC
    mov rax, qword ptr [g_winmm_procs + 1280]
    test rax, rax
    jz slow_160
    jmp rax
slow_160:
    mov eax, 160
    jmp winmm_lazy_dispatch
proxy_waveOutGetDevCapsA ENDP
PUBLIC proxy_waveOutGetDevCapsW
proxy_waveOutGetDevCapsW PROC
    mov rax, qword ptr [g_winmm_procs + 1288]
    test rax, rax
    jz slow_161
    jmp rax
slow_161:
    mov eax, 161
    jmp winmm_lazy_dispatch
proxy_waveOutGetDevCapsW ENDP
PUBLIC proxy_waveOutGetErrorTextA
proxy_waveOutGetErrorTextA PROC
    mov rax, qword ptr [g_winmm_procs + 1296]
    test rax, rax
    jz slow_162
    jmp rax
slow_162:
    mov eax, 162
    jmp winmm_lazy_dispatch
proxy_waveOutGetErrorTextA ENDP
PUBLIC proxy_waveOutGetErrorTextW
proxy_waveOutGetErrorTextW PROC
    mov rax, qword ptr [g_winmm_procs + 1304]
    test rax, rax
    jz slow_163
    jmp rax
slow_163:
    mov eax, 163
    jmp winmm_lazy_dispatch
proxy_waveOutGetErrorTextW ENDP
PUBLIC proxy_waveOutGetID
proxy_waveOutGetID PROC
    mov rax, qword ptr [g_winmm_procs + 1312]
    test rax, rax
    jz slow_164
    jmp rax
slow_164:
    mov eax, 164
    jmp winmm_lazy_dispatch
proxy_waveOutGetID ENDP
PUBLIC proxy_waveOutGetNumDevs
proxy_waveOutGetNumDevs PROC
    mov rax, qword ptr [g_winmm_procs + 1320]
    test rax, rax
    jz slow_165
    jmp rax
slow_165:
    mov eax, 165
    jmp winmm_lazy_dispatch
proxy_waveOutGetNumDevs ENDP
PUBLIC proxy_waveOutGetPitch
proxy_waveOutGetPitch PROC
    mov rax, qword ptr [g_winmm_procs + 1328]
    test rax, rax
    jz slow_166
    jmp rax
slow_166:
    mov eax, 166
    jmp winmm_lazy_dispatch
proxy_waveOutGetPitch ENDP
PUBLIC proxy_waveOutGetPlaybackRate
proxy_waveOutGetPlaybackRate PROC
    mov rax, qword ptr [g_winmm_procs + 1336]
    test rax, rax
    jz slow_167
    jmp rax
slow_167:
    mov eax, 167
    jmp winmm_lazy_dispatch
proxy_waveOutGetPlaybackRate ENDP
PUBLIC proxy_waveOutGetPosition
proxy_waveOutGetPosition PROC
    mov rax, qword ptr [g_winmm_procs + 1344]
    test rax, rax
    jz slow_168
    jmp rax
slow_168:
    mov eax, 168
    jmp winmm_lazy_dispatch
proxy_waveOutGetPosition ENDP
PUBLIC proxy_waveOutGetVolume
proxy_waveOutGetVolume PROC
    mov rax, qword ptr [g_winmm_procs + 1352]
    test rax, rax
    jz slow_169
    jmp rax
slow_169:
    mov eax, 169
    jmp winmm_lazy_dispatch
proxy_waveOutGetVolume ENDP
PUBLIC proxy_waveOutMessage
proxy_waveOutMessage PROC
    mov rax, qword ptr [g_winmm_procs + 1360]
    test rax, rax
    jz slow_170
    jmp rax
slow_170:
    mov eax, 170
    jmp winmm_lazy_dispatch
proxy_waveOutMessage ENDP
PUBLIC proxy_waveOutOpen
proxy_waveOutOpen PROC
    mov rax, qword ptr [g_winmm_procs + 1368]
    test rax, rax
    jz slow_171
    jmp rax
slow_171:
    mov eax, 171
    jmp winmm_lazy_dispatch
proxy_waveOutOpen ENDP
PUBLIC proxy_waveOutPause
proxy_waveOutPause PROC
    mov rax, qword ptr [g_winmm_procs + 1376]
    test rax, rax
    jz slow_172
    jmp rax
slow_172:
    mov eax, 172
    jmp winmm_lazy_dispatch
proxy_waveOutPause ENDP
PUBLIC proxy_waveOutPrepareHeader
proxy_waveOutPrepareHeader PROC
    mov rax, qword ptr [g_winmm_procs + 1384]
    test rax, rax
    jz slow_173
    jmp rax
slow_173:
    mov eax, 173
    jmp winmm_lazy_dispatch
proxy_waveOutPrepareHeader ENDP
PUBLIC proxy_waveOutReset
proxy_waveOutReset PROC
    mov rax, qword ptr [g_winmm_procs + 1392]
    test rax, rax
    jz slow_174
    jmp rax
slow_174:
    mov eax, 174
    jmp winmm_lazy_dispatch
proxy_waveOutReset ENDP
PUBLIC proxy_waveOutRestart
proxy_waveOutRestart PROC
    mov rax, qword ptr [g_winmm_procs + 1400]
    test rax, rax
    jz slow_175
    jmp rax
slow_175:
    mov eax, 175
    jmp winmm_lazy_dispatch
proxy_waveOutRestart ENDP
PUBLIC proxy_waveOutSetPitch
proxy_waveOutSetPitch PROC
    mov rax, qword ptr [g_winmm_procs + 1408]
    test rax, rax
    jz slow_176
    jmp rax
slow_176:
    mov eax, 176
    jmp winmm_lazy_dispatch
proxy_waveOutSetPitch ENDP
PUBLIC proxy_waveOutSetPlaybackRate
proxy_waveOutSetPlaybackRate PROC
    mov rax, qword ptr [g_winmm_procs + 1416]
    test rax, rax
    jz slow_177
    jmp rax
slow_177:
    mov eax, 177
    jmp winmm_lazy_dispatch
proxy_waveOutSetPlaybackRate ENDP
PUBLIC proxy_waveOutSetVolume
proxy_waveOutSetVolume PROC
    mov rax, qword ptr [g_winmm_procs + 1424]
    test rax, rax
    jz slow_178
    jmp rax
slow_178:
    mov eax, 178
    jmp winmm_lazy_dispatch
proxy_waveOutSetVolume ENDP
PUBLIC proxy_waveOutUnprepareHeader
proxy_waveOutUnprepareHeader PROC
    mov rax, qword ptr [g_winmm_procs + 1432]
    test rax, rax
    jz slow_179
    jmp rax
slow_179:
    mov eax, 179
    jmp winmm_lazy_dispatch
proxy_waveOutUnprepareHeader ENDP
PUBLIC proxy_waveOutWrite
proxy_waveOutWrite PROC
    mov rax, qword ptr [g_winmm_procs + 1440]
    test rax, rax
    jz slow_180
    jmp rax
slow_180:
    mov eax, 180
    jmp winmm_lazy_dispatch
proxy_waveOutWrite ENDP
END
