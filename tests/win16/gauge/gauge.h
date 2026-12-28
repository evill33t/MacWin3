/* Window class "Gauge", public to every program (CS_GLOBALCLASS) */
#define GAUGECLASS "Gauge"
#define GM_SETPOS  (WM_USER + 1)        /* wParam = 0..100, returns the old one */
#define GM_GETPOS  (WM_USER + 2)
#define GM_SETRGB  (WM_USER + 3)        /* lParam = colour of the bar */
#define GS_VERT    0x0001L
#define GN_FULL    1                    /* sent to the parent with WM_COMMAND */

int  FAR PASCAL GaugeUsers(void);                          /* programs using the library */
int  FAR PASCAL GaugeShare(int nAdd);                      /* a counter all of them see */
BOOL FAR PASCAL GaugeHook(HWND hNotify, BOOL fOn);         /* counts key strokes of all programs */
WORD FAR PASCAL GaugeKeys(void);
BOOL FAR PASCAL GaugePut(LPCSTR lpName, LPCSTR lpValue);   /* a private atom and shared memory */
int  FAR PASCAL GaugeGet(LPCSTR lpName, LPSTR lpBuf, int cb);
