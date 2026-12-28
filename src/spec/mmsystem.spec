# MMSYSTEM - multimedia services.
# Columns: ordinal, export name, convention, return, arguments (left to right). The trailing
# comment gives the mixed-case name and the number of argument bytes the callee removes.

1    WEP                          pascal   sword sword                                           # 2 bytes; library exit procedure
2    SNDPLAYSOUND                 pascal   word  segptr word                                     # sndPlaySound, 6 bytes; name, or address of a RIFF image with SND_MEMORY, or NULL to stop
3    CPLAPPLET                    pascal   long  word word long long                             # CPlApplet, 12 bytes; not in the module definition file; exported by the prebuilt binary only, may be absent in retail builds # undocumented
5    MMSYSTEMGETVERSION           pascal   word                                                  # mmsystemGetVersion, 0 bytes; high byte major, low byte minor
6    DRIVERPROC                   pascal   long  long word word long long                        # DriverProc, 16 bytes; installable-driver entry of the library itself # undocumented
30   OUTPUTDEBUGSTR               pascal   void  str                                             # OutputDebugStr, 4 bytes
31   DRIVERCALLBACK               pascal   word  long word word word long long long              # DriverCallback, 22 bytes; device driver kit
32   STACKENTER                   register void                                                  # StackEnter; no arguments; switches SS:SP to an interrupt stack, all other registers preserved
33   STACKLEAVE                   register void                                                  # StackLeave; no arguments; undoes StackEnter, all other registers preserved
34   MMDRVINSTALL                 pascal   word  word segptr word                                # mmDrvInstall, 8 bytes; driver handle, message procedure, flags # undocumented
101  JOYGETNUMDEVS                pascal   word                                                  # joyGetNumDevs, 0 bytes
102  JOYGETDEVCAPS                pascal   word  word segptr word                                # joyGetDevCaps, 8 bytes
103  JOYGETPOS                    pascal   word  word segptr                                     # joyGetPos, 6 bytes
104  JOYGETTHRESHOLD              pascal   word  word segptr                                     # joyGetThreshold, 6 bytes
105  JOYRELEASECAPTURE            pascal   word  word                                            # joyReleaseCapture, 2 bytes
106  JOYSETCAPTURE                pascal   word  word word word word                             # joySetCapture, 8 bytes
107  JOYSETTHRESHOLD              pascal   word  word word                                       # joySetThreshold, 4 bytes
109  JOYSETCALIBRATION            pascal   word  word segptr segptr segptr segptr segptr segptr  # joySetCalibration, 26 bytes; joystick id and six WORD pointers # undocumented
201  MIDIOUTGETNUMDEVS            pascal   word                                                  # midiOutGetNumDevs, 0 bytes
202  MIDIOUTGETDEVCAPS            pascal   word  word segptr word                                # midiOutGetDevCaps, 8 bytes
203  MIDIOUTGETERRORTEXT          pascal   word  word segptr word                                # midiOutGetErrorText, 8 bytes
204  MIDIOUTOPEN                  pascal   word  segptr word long long long                      # midiOutOpen, 18 bytes
205  MIDIOUTCLOSE                 pascal   word  word                                            # midiOutClose, 2 bytes
206  MIDIOUTPREPAREHEADER         pascal   word  word segptr word                                # midiOutPrepareHeader, 8 bytes
207  MIDIOUTUNPREPAREHEADER       pascal   word  word segptr word                                # midiOutUnprepareHeader, 8 bytes
208  MIDIOUTSHORTMSG              pascal   word  word long                                       # midiOutShortMsg, 6 bytes
209  MIDIOUTLONGMSG               pascal   word  word segptr word                                # midiOutLongMsg, 8 bytes
210  MIDIOUTRESET                 pascal   word  word                                            # midiOutReset, 2 bytes
211  MIDIOUTGETVOLUME             pascal   word  word segptr                                     # midiOutGetVolume, 6 bytes
212  MIDIOUTSETVOLUME             pascal   word  word long                                       # midiOutSetVolume, 6 bytes
213  MIDIOUTCACHEPATCHES          pascal   word  word word segptr word                           # midiOutCachePatches, 10 bytes
214  MIDIOUTCACHEDRUMPATCHES      pascal   word  word word segptr word                           # midiOutCacheDrumPatches, 10 bytes
215  MIDIOUTGETID                 pascal   word  word segptr                                     # midiOutGetID, 6 bytes
216  MIDIOUTMESSAGE               pascal   long  word word long long                             # midiOutMessage, 12 bytes
301  MIDIINGETNUMDEVS             pascal   word                                                  # midiInGetNumDevs, 0 bytes
302  MIDIINGETDEVCAPS             pascal   word  word segptr word                                # midiInGetDevCaps, 8 bytes
303  MIDIINGETERRORTEXT           pascal   word  word segptr word                                # midiInGetErrorText, 8 bytes
304  MIDIINOPEN                   pascal   word  segptr word long long long                      # midiInOpen, 18 bytes
305  MIDIINCLOSE                  pascal   word  word                                            # midiInClose, 2 bytes
306  MIDIINPREPAREHEADER          pascal   word  word segptr word                                # midiInPrepareHeader, 8 bytes
307  MIDIINUNPREPAREHEADER        pascal   word  word segptr word                                # midiInUnprepareHeader, 8 bytes
308  MIDIINADDBUFFER              pascal   word  word segptr word                                # midiInAddBuffer, 8 bytes
309  MIDIINSTART                  pascal   word  word                                            # midiInStart, 2 bytes
310  MIDIINSTOP                   pascal   word  word                                            # midiInStop, 2 bytes
311  MIDIINRESET                  pascal   word  word                                            # midiInReset, 2 bytes
312  MIDIINGETID                  pascal   word  word segptr                                     # midiInGetID, 6 bytes
313  MIDIINMESSAGE                pascal   long  word word long long                             # midiInMessage, 12 bytes
350  AUXGETNUMDEVS                pascal   word                                                  # auxGetNumDevs, 0 bytes
351  AUXGETDEVCAPS                pascal   word  word segptr word                                # auxGetDevCaps, 8 bytes
352  AUXGETVOLUME                 pascal   word  word segptr                                     # auxGetVolume, 6 bytes
353  AUXSETVOLUME                 pascal   word  word long                                       # auxSetVolume, 6 bytes
354  AUXOUTMESSAGE                pascal   long  word word long long                             # auxOutMessage, 12 bytes
401  WAVEOUTGETNUMDEVS            pascal   word                                                  # waveOutGetNumDevs, 0 bytes
402  WAVEOUTGETDEVCAPS            pascal   word  word segptr word                                # waveOutGetDevCaps, 8 bytes
403  WAVEOUTGETERRORTEXT          pascal   word  word segptr word                                # waveOutGetErrorText, 8 bytes
404  WAVEOUTOPEN                  pascal   word  segptr word segptr long long long               # waveOutOpen, 22 bytes
405  WAVEOUTCLOSE                 pascal   word  word                                            # waveOutClose, 2 bytes
406  WAVEOUTPREPAREHEADER         pascal   word  word segptr word                                # waveOutPrepareHeader, 8 bytes
407  WAVEOUTUNPREPAREHEADER       pascal   word  word segptr word                                # waveOutUnprepareHeader, 8 bytes
408  WAVEOUTWRITE                 pascal   word  word segptr word                                # waveOutWrite, 8 bytes
409  WAVEOUTPAUSE                 pascal   word  word                                            # waveOutPause, 2 bytes
410  WAVEOUTRESTART               pascal   word  word                                            # waveOutRestart, 2 bytes
411  WAVEOUTRESET                 pascal   word  word                                            # waveOutReset, 2 bytes
412  WAVEOUTGETPOSITION           pascal   word  word segptr word                                # waveOutGetPosition, 8 bytes
413  WAVEOUTGETPITCH              pascal   word  word segptr                                     # waveOutGetPitch, 6 bytes
414  WAVEOUTSETPITCH              pascal   word  word long                                       # waveOutSetPitch, 6 bytes
415  WAVEOUTGETVOLUME             pascal   word  word segptr                                     # waveOutGetVolume, 6 bytes
416  WAVEOUTSETVOLUME             pascal   word  word long                                       # waveOutSetVolume, 6 bytes
417  WAVEOUTGETPLAYBACKRATE       pascal   word  word segptr                                     # waveOutGetPlaybackRate, 6 bytes
418  WAVEOUTSETPLAYBACKRATE       pascal   word  word long                                       # waveOutSetPlaybackRate, 6 bytes
419  WAVEOUTBREAKLOOP             pascal   word  word                                            # waveOutBreakLoop, 2 bytes
420  WAVEOUTGETID                 pascal   word  word segptr                                     # waveOutGetID, 6 bytes
421  WAVEOUTMESSAGE               pascal   long  word word long long                             # waveOutMessage, 12 bytes
501  WAVEINGETNUMDEVS             pascal   word                                                  # waveInGetNumDevs, 0 bytes
502  WAVEINGETDEVCAPS             pascal   word  word segptr word                                # waveInGetDevCaps, 8 bytes
503  WAVEINGETERRORTEXT           pascal   word  word segptr word                                # waveInGetErrorText, 8 bytes
504  WAVEINOPEN                   pascal   word  segptr word segptr long long long               # waveInOpen, 22 bytes
505  WAVEINCLOSE                  pascal   word  word                                            # waveInClose, 2 bytes
506  WAVEINPREPAREHEADER          pascal   word  word segptr word                                # waveInPrepareHeader, 8 bytes
507  WAVEINUNPREPAREHEADER        pascal   word  word segptr word                                # waveInUnprepareHeader, 8 bytes
508  WAVEINADDBUFFER              pascal   word  word segptr word                                # waveInAddBuffer, 8 bytes
509  WAVEINSTART                  pascal   word  word                                            # waveInStart, 2 bytes
510  WAVEINSTOP                   pascal   word  word                                            # waveInStop, 2 bytes
511  WAVEINRESET                  pascal   word  word                                            # waveInReset, 2 bytes
512  WAVEINGETPOSITION            pascal   word  word segptr word                                # waveInGetPosition, 8 bytes
513  WAVEINGETID                  pascal   word  word segptr                                     # waveInGetID, 6 bytes
514  WAVEINMESSAGE                pascal   long  word word long long                             # waveInMessage, 12 bytes
601  TIMEGETSYSTEMTIME            pascal   word  segptr word                                     # timeGetSystemTime, 6 bytes
602  TIMESETEVENT                 pascal   word  word word segptr long word                      # timeSetEvent, 14 bytes; args: delay ms, resolution ms, callback, user data, flags
603  TIMEKILLEVENT                pascal   word  word                                            # timeKillEvent, 2 bytes
604  TIMEGETDEVCAPS               pascal   word  segptr word                                     # timeGetDevCaps, 6 bytes
605  TIMEBEGINPERIOD              pascal   word  word                                            # timeBeginPeriod, 2 bytes
606  TIMEENDPERIOD                pascal   word  word                                            # timeEndPeriod, 2 bytes
607  TIMEGETTIME                  pascal   long                                                  # timeGetTime, 0 bytes
701  MCISENDCOMMAND               pascal   long  word word long long                             # mciSendCommand, 12 bytes; args: device id, message, flags, parameter block
702  MCISENDSTRING                pascal   long  str segptr word word                            # mciSendString, 12 bytes
703  MCIGETDEVICEID               pascal   word  str                                             # mciGetDeviceID, 4 bytes
704  MCIPARSECOMMAND              pascal   word  word segptr str segptr segptr                   # mciParseCommand, 18 bytes; 18 bytes nominal, but the exported routine is a NEAR procedure and cannot be called from outside # undocumented
705  MCILOADCOMMANDRESOURCE       pascal   word  word str word                                   # mciLoadCommandResource, 8 bytes; device driver kit
706  MCIGETERRORSTRING            pascal   word  long segptr word                                # mciGetErrorString, 10 bytes
707  MCISETDRIVERDATA             pascal   word  word long                                       # mciSetDriverData, 6 bytes; device driver kit
708  MCIGETDRIVERDATA             pascal   long  word                                            # mciGetDriverData, 2 bytes; device driver kit
710  MCIDRIVERYIELD               pascal   word  word                                            # mciDriverYield, 2 bytes; device driver kit
711  MCIDRIVERNOTIFY              pascal   word  word word word                                  # mciDriverNotify, 6 bytes; device driver kit
712  MCIEXECUTE                   pascal   word  str                                             # mciExecute, 4 bytes
713  MCIFREECOMMANDRESOURCE       pascal   word  word                                            # mciFreeCommandResource, 2 bytes; device driver kit
714  MCISETYIELDPROC              pascal   word  word segptr long                                # mciSetYieldProc, 10 bytes
715  MCIGETDEVICEIDFROMELEMENTID  pascal   word  long str                                        # mciGetDeviceIDFromElementID, 8 bytes
716  MCIGETYIELDPROC              pascal   long  word segptr                                     # mciGetYieldProc, 6 bytes
717  MCIGETCREATORTASK            pascal   word  word                                            # mciGetCreatorTask, 2 bytes
900  MMTASKCREATE                 pascal   word  segptr segptr long                              # mmTaskCreate, 12 bytes; device driver kit; args: task procedure, task handle pointer, instance data
902  MMTASKBLOCK                  pascal   word  word                                            # mmTaskBlock, 2 bytes; device driver kit
903  MMTASKSIGNAL                 pascal   word  word                                            # mmTaskSignal, 2 bytes; device driver kit
904  MMGETCURRENTTASK             pascal   word                                                  # mmGetCurrentTask, 0 bytes; device driver kit
905  MMTASKYIELD                  pascal   void                                                  # mmTaskYield, 0 bytes; device driver kit
1100 DRVOPEN                      pascal   word  str str long                                    # DrvOpen, 12 bytes; same contract as USER OpenDriver
1101 DRVCLOSE                     pascal   long  word long long                                  # DrvClose, 10 bytes; same contract as USER CloseDriver
1102 DRVSENDMESSAGE               pascal   long  word word long long                             # DrvSendMessage, 12 bytes; same contract as USER SendDriverMessage
1103 DRVGETMODULEHANDLE           pascal   word  word                                            # DrvGetModuleHandle, 2 bytes; same contract as USER GetDriverModuleHandle
1104 DRVDEFDRIVERPROC             pascal   long  long word word long long                        # DrvDefDriverProc, 16 bytes; same contract as USER DefDriverProc
1210 MMIOOPEN                     pascal   word  segptr segptr long                              # mmioOpen, 12 bytes; file name is a string but may be rewritten (MMIO_PARSE, MMIO_GETTEMP)
1211 MMIOCLOSE                    pascal   word  word word                                       # mmioClose, 4 bytes
1212 MMIOREAD                     pascal   long  word segptr long                                # mmioRead, 10 bytes; huge buffer
1213 MMIOWRITE                    pascal   long  word segptr long                                # mmioWrite, 10 bytes; huge buffer
1214 MMIOSEEK                     pascal   long  word long sword                                 # mmioSeek, 8 bytes
1215 MMIOGETINFO                  pascal   word  word segptr word                                # mmioGetInfo, 8 bytes
1216 MMIOSETINFO                  pascal   word  word segptr word                                # mmioSetInfo, 8 bytes
1217 MMIOSETBUFFER                pascal   word  word segptr long word                           # mmioSetBuffer, 12 bytes
1218 MMIOFLUSH                    pascal   word  word word                                       # mmioFlush, 4 bytes
1219 MMIOADVANCE                  pascal   word  word segptr word                                # mmioAdvance, 8 bytes
1220 MMIOSTRINGTOFOURCC           pascal   long  str word                                        # mmioStringToFOURCC, 6 bytes
1221 MMIOINSTALLIOPROC            pascal   long  long segptr long                                # mmioInstallIOProc, 12 bytes
1222 MMIOSENDMESSAGE              pascal   long  word word long long                             # mmioSendMessage, 12 bytes
1223 MMIODESCEND                  pascal   word  word segptr segptr word                         # mmioDescend, 12 bytes
1224 MMIOASCEND                   pascal   word  word segptr word                                # mmioAscend, 8 bytes
1225 MMIOCREATECHUNK              pascal   word  word segptr word                                # mmioCreateChunk, 8 bytes
1226 MMIORENAME                   pascal   word  str str segptr long                             # mmioRename, 16 bytes
