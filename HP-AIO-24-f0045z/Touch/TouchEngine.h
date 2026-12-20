#ifndef TOUCH_ENGINE_H
#define TOUCH_ENGINE_H

/* Start reading the Melfas panel and posting pointer events. Safe to call once. */
void TouchEngineStart(void);
void TouchEngineStop(void);

/* Short status for the menu bar: waiting, connected, or which permission is missing. */
const char *TouchEngineStatus(void);

/* Called on the main thread whenever the status string changes. */
void TouchEngineSetStatusHandler(void (*handler)(const char *status));

#endif
