// ==============================================================================
//    fingerpinger.cpp
//
//    tracking fingers on a macbook trackpad
//
//    Authors:    Michael & Max Egger, updated by Joe Steccato 2026 & Mathieu Chamagne 2027
//    Copyright:    2009 [ a n y m a ]
//    Website:    www.anyma.ch
//
//  Based on:     https://web.archive.org/web/20150303153449/http://www.steike.com/code/multitouch/
//
//    License:    GNU GPL 2.0 www.gnu.org
//
//    Version:    2027-01-01
// ==============================================================================



#include "ext.h"                  // you must include this - it contains the external object's link to available Max functions
#include "ext_obex.h"
#include "ext_common.h"
#include <assert.h>
#include <list>
#include <map>
#include <vector>
#include <algorithm>
#include <CoreFoundation/CoreFoundation.h>
#include "MultitouchSupport.h"
#include <ext_critical.h>
#include <ApplicationServices/ApplicationServices.h>
#include <atomic>
#include <math.h>
#include <thread>
#include <IOKit/IOKitLib.h>
using namespace std;

// #define DEBUG_INSTANCE_MAP 1


// ==============================================================================
// Helper structure for one frame of finger data, with simple reference counting
// ------------------------------------------------------------------------------

typedef struct _FingeFrame {
    int refcount;
    int size;
    Finger finger[0];    // Variable size, number of elements given in 'size'
} FingerFrame;

static FingerFrame* make_frame(int nFingers, Finger* data)
{
    FingerFrame* frame = (FingerFrame*)::malloc(sizeof(FingerFrame) + nFingers*sizeof(Finger));
    if (!frame) return 0;    // allocation failed
    
    frame->refcount = 1;
    frame->size = nFingers;
    ::memcpy(frame->finger, data, nFingers*sizeof(Finger));
    return frame;
}

static FingerFrame* retain_frame(FingerFrame* frame) {
    ++frame->refcount;
    return frame;
}

static void release_frame(FingerFrame* frame)
{
    assert(frame->refcount >= 1);
    if (--frame->refcount <= 0) {
        ::free(frame);
    }
}


// Can't use the global critical section, because sometimes it's locked from the
// outside during a free. This in turn leads to dead locks in the multitouch
// callback function. Instead, we create our own in main(), which wee will leak
// because there's no place where we can free it.
t_critical crit;


// ==============================================================================
// RAII Helpers for critical section handling
// ------------------------------------------------------------------------------
namespace {
    struct lock_critical {
        lock_critical() { critical_enter(crit); }
        ~lock_critical() { critical_exit(crit); }
    };

    struct unlock_critical {
        unlock_critical() { critical_exit(crit); }
        ~unlock_critical() { critical_enter(crit); }
    };
}

// ==============================================================================
// Our External's Memory structure
// ------------------------------------------------------------------------------

typedef std::list<FingerFrame*> FingerQueue;

typedef struct _multitouch                // defines our object's internal variables for each instance in a patch
{
    t_object         p_ob;                // object header - ALL max external MUST begin with this...
    void             *out_list;            // outlet for finger data
    void            *out_bang;            // bang out for start of frame
    void            *out_info;            // device list for a umenu (getdevices)
    void            *evt_qelem;            // qelem to trigger output of finger events
    MTDeviceRef     dev;                // reference to the multitouch device
    FingerQueue        *evts;                // queue of finger frames we still have to report
    long            block;                // @exclusive (alias @block): the system ignores this trackpad
    bool            blocking;             // this instance counts in s_block_clients
    MTDeviceRef     blocked_dev;          // device registered in s_blocked_devs
    
} t_multitouch;

static t_class *s_multitouch_class = NULL;    // global pointer to the object class - so max can reference the object


typedef std::list<t_multitouch*> InstanceList;
typedef std::map<MTDeviceRef, InstanceList> InstanceMap;

/*! Maps each open multitouch device to a list of fingerpinger instances.
    It is used in the callback function to find out which objects need to
    output the data. Declared as a pointer so we don't have to rely on Max
    calling the constructor. */
static InstanceMap* instances = NULL;
                                                    

// ==============================================================================
// Function Prototypes
// ------------------------------------------------------------------------------

extern "C" {int C74_EXPORT main(void);}

static void *multitouch_new(t_symbol *s, long argc, t_atom *argv);
static void multitouch_free(t_multitouch *x);
static void multitouch_int(t_multitouch *x,long n);
static void multitouch_output(t_multitouch *x);
static void multitouch_update_block(t_multitouch *x);
static t_max_err multitouch_block_set(t_multitouch *x, void *attr, long ac, t_atom *av);

static void multitouch_open_device(t_multitouch* x, MTDeviceRef dev);
static void multitouch_close_device(t_multitouch* x, MTDeviceRef dev);

// ==============================================================================
// Implementation
// ------------------------------------------------------------------------------



// ==============================================================================
// @exclusive (alias @block): the system ignores the selected trackpad (no cursor, clicks, scroll, gestures).
//
// 1. The device is started with MTDeviceStart(dev, MT_MODE_NO_POINTER): the
//    trackpad then stops moving the cursor while its contacts still reach us.
//    Found by accident: the original fingerpinger header declared
//    MTDeviceStart without its "mode" argument, so a random value was passed
//    and the cursor sometimes stopped. Restarting with mode 0 (or stopping the
//    device) gives the pointer back.
// 2. A CGEventTap drops the clicks, scrolls and gestures whose sender (event
//    field 87, undocumented) is the blocked device, in case the mode lets
//    some through. Needs Max in Accessibility; without it only 1. applies.
//    The tap runs on its own thread so Max's main thread never delays events.
// ------------------------------------------------------------------------------

static const int MT_MODE_NO_POINTER = 0x40000000;   // found by testing each bit (macOS 27, MacBook Pro M2 + Magic Trackpad 1)
static std::map<MTDeviceRef, int>* s_dev_mode = NULL;   // mode each open device was started with (under crit)

static std::atomic<int>    s_fingers_down(0);      // fingers in the latest frame of a blocked device
static std::atomic<double> s_last_touch(0.);       // CFAbsoluteTime of the last frame with fingers
static std::atomic<int>    s_block_clients(0);     // instances with @block 1 and an open device
static const double        BLOCK_LINGER = 0.35;    // seconds after lift-off still blocked

static CFMachPortRef   s_tap = NULL;
static CFRunLoopRef    s_tap_runloop = NULL;
static std::thread*    s_tap_thread = NULL;
static bool            s_tap_hid = false;

// Per-device blocking. Every CGEvent carries, in the undocumented field 87,
// the registry ID of the service that produced it. For a trackpad that is the
// AppleMultitouchDevice that MultitouchSupport gives us (MTDeviceGetService). So we drop only the
// events whose sender is one of the blocked devices; the other trackpads and
// mice keep working.
static const CGEventField  kSenderIDField = (CGEventField)87;
static const int           MAX_BLOCKED = 8;
static std::atomic<uint64_t>    s_blocked_senders[MAX_BLOCKED];   // 0 = free slot
static std::atomic<MTDeviceRef> s_blocked_devs[MAX_BLOCKED];


extern "C" io_service_t MTDeviceGetService(MTDeviceRef);

static uint64_t sender_id_for_device(MTDeviceRef dev)
{
    // the sender is the AppleMultitouchDevice service itself (checked with
    // event logging on a MacBook Pro + Magic Trackpad 1)
    io_service_t svc = MTDeviceGetService(dev);
    if (!svc) return 0;
    uint64_t id = 0;
    IORegistryEntryGetRegistryEntryID(svc, &id);
    return id;
}

static bool device_blocked(MTDeviceRef dev)
{
    for (int i = 0; i < MAX_BLOCKED; ++i) if (s_blocked_devs[i].load() == dev) return true;
    return false;
}

static int sender_blocked(uint64_t sender)   // 1 blocked, 0 not, -1 unknown sender
{
    if (sender == 0) return -1;
    for (int i = 0; i < MAX_BLOCKED; ++i) if (s_blocked_senders[i].load() == sender) return 1;
    return 0;
}

static bool touch_active()
{
    if (s_fingers_down.load() > 0) return true;
    return (CFAbsoluteTimeGetCurrent() - s_last_touch.load()) < BLOCK_LINGER;
}

static bool is_move(CGEventType type)
{
    return type == kCGEventMouseMoved || type == kCGEventLeftMouseDragged
        || type == kCGEventRightMouseDragged || type == kCGEventOtherMouseDragged;
}

static CGEventRef tap_callback(CGEventTapProxy proxy, CGEventType type, CGEventRef event, void* refcon)
{
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
        if (s_tap) CGEventTapEnable(s_tap, true);
        return event;
    }
    if (s_block_clients.load() <= 0) return event;
    uint64_t sender = (uint64_t)CGEventGetIntegerValueField(event, kSenderIDField);
    int blocked = sender_blocked(sender);
    if (blocked < 0) {
        // event without a sender: fall back on timing
        blocked = touch_active() ? 1 : 0;
    }
    if (blocked) return NULL;
    return event;
}

static CGEventMask tap_mask()
{
    CGEventMask m = 0;
    int types[] = {
        kCGEventMouseMoved, kCGEventLeftMouseDown, kCGEventLeftMouseUp, kCGEventLeftMouseDragged,
        kCGEventRightMouseDown, kCGEventRightMouseUp, kCGEventRightMouseDragged,
        kCGEventOtherMouseDown, kCGEventOtherMouseUp, kCGEventOtherMouseDragged,
        kCGEventScrollWheel,
        18, 19, 20,        // NSEventTypeRotate, BeginGesture, EndGesture
        29, 30, 31, 32,    // Gesture, Magnify, Swipe, SmartMagnify
        34                 // Pressure (force touch)
    };
    for (int t : types) m |= CGEventMaskBit(t);
    return m;
}

static bool tap_start()
{
    if (s_tap) return true;
    // HID tap first, session tap otherwise.
    s_tap_hid = true;
    s_tap = CGEventTapCreate(kCGHIDEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault,
                             tap_mask(), tap_callback, NULL);
    if (!s_tap) {
        s_tap_hid = false;
        s_tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault,
                                 tap_mask(), tap_callback, NULL);
    }
    if (!s_tap) return false;
    std::atomic<bool> ready(false);
    s_tap_thread = new std::thread([&ready]() {
        s_tap_runloop = CFRunLoopGetCurrent();
        CFRetain(s_tap_runloop);
        CFRunLoopSourceRef src = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, s_tap, 0);
        CFRunLoopAddSource(s_tap_runloop, src, kCFRunLoopCommonModes);
        CGEventTapEnable(s_tap, true);
        ready = true;
        CFRunLoopRun();
        CFRunLoopRemoveSource(s_tap_runloop, src, kCFRunLoopCommonModes);
        CFRelease(src);
    });
    while (!ready) std::this_thread::yield();
    return true;
}

static void tap_stop()
{
    if (!s_tap) return;
    CGEventTapEnable(s_tap, false);
    CFRunLoopStop(s_tap_runloop);
    s_tap_thread->join();
    delete s_tap_thread; s_tap_thread = NULL;
    CFRelease(s_tap_runloop); s_tap_runloop = NULL;
    CFMachPortInvalidate(s_tap);
    CFRelease(s_tap); s_tap = NULL;
}

//--------------------------------------------------------------------------
// - Callback
//--------------------------------------------------------------------------

static int callback(MTDeviceRef device, Finger *data, int nFingers, double timestamp, int frame) {
    // touch state for cursor blocking, updated before taking the lock
    if (device_blocked(device)) {
        s_fingers_down = nFingers;
        if (nFingers > 0) s_last_touch = CFAbsoluteTimeGetCurrent();
    }

    // critical section 0 must be locked at any time we access 'instances' or a t_multitouch
    lock_critical lock;
    if (instances == NULL) return 0;    // May happen if we are currently closing the last device
    
    InstanceMap::iterator it = instances->find(device);
    if (it == instances->end()) return 0;    // May happen if we are currently closing the device
    
    // Copy the finger data into a new frame structure
    FingerFrame* new_frame = make_frame(nFingers, data);
    if (!new_frame) return 0;
    
    // Append the frame data to the queues of all concerned fingerpinger instances
    for (InstanceList::iterator ob = it->second.begin(); ob != it->second.end(); ++ob) {
        (*ob)->evts->push_back(retain_frame(new_frame));
        qelem_set((*ob)->evt_qelem);
    }
    
    // release our reference to the frame we got from make_frame()
    release_frame(new_frame);
    
    return 0;
}

static void multitouch_output(t_multitouch *x) {
    t_atom myList[14];
    
    // The while condition must be inside a critical section.
    lock_critical lock;
    while (!x->evts->empty()) {
        FingerFrame* frame = NULL;
        {
            unlock_critical unlock; // Release critical section while doing output
            outlet_bang(x->out_bang);
        
            // Once created, frames are read-only, so as long as we have a reference
            // on it we can safely access the frame outside of the critical section
            frame = x->evts->front();
            for (int i = 0; i < frame->size; ++i) {
                Finger& f = frame->finger[i];
                 atom_setfloat(myList, i);
                 atom_setfloat(myList + 1 , f.frame);
                 atom_setfloat(myList + 2 , f.angle);
                 atom_setfloat(myList + 3 , f.majorAxis);
                 atom_setfloat(myList + 4 , f.minorAxis);
                 atom_setfloat(myList + 5 , f.normalized.pos.x);
                 atom_setfloat(myList + 6 , f.normalized.pos.y);
                 atom_setfloat(myList + 7 , f.normalized.vel.x);
                 atom_setfloat(myList + 8 , f.normalized.vel.y);
                 atom_setfloat(myList + 9 , f.identifier);
                 atom_setfloat(myList + 10, f.state);
                 atom_setfloat(myList + 11, f.size);
                 atom_setfloat(myList + 12, f.pressure);
                 atom_setfloat(myList + 13, f.density);
                outlet_list(x->out_list, 0L, 14, myList);
            }
            // Re-acquire critical section to protect manipulation of frame refcount,
            // event queue updating and 'while' condition.
        }
        release_frame(frame);
        x->evts->pop_front();
    }
}

//--------------------------------------------------------------------------
// - On / Off
//--------------------------------------------------------------------------
#ifdef DEBUG_INSTANCE_MAP
static void print_instances(t_multitouch const* x)
{
    post("instances: ");
    if (!instances) {
        post("NULL");
        return;
    }
    for (InstanceMap::const_iterator it = instances->begin(); it != instances->end(); ++it) {
        post("%p ->", it->first);
        for (InstanceList::const_iterator ob = it->second.begin(); ob != it->second.end(); ++ob)
            post(" %p,", (*ob));
    }
}
#endif

static void multitouch_open_device(t_multitouch* x, MTDeviceRef dev)
{
    // NOTE: We assume that we are in critical section 0 when entering this function!
    
    assert(dev);
    // Create instance map if there is none.
    if (!instances) instances = new InstanceMap;
    
    // Check if this device is already in the map.
    InstanceMap::iterator i = instances->find(dev);
    if (i == instances->end()) {
        // If not, open the device and insert it into the map
        CFRetain(dev);
        (*instances)[dev] = InstanceList(1, x);
        x->dev = dev;
        
        // Exit critical section during open to avoid potential deadlocks in callback;
        // WARNING: we must assume that all iterators become invalid at this point
        // because another thread might modify 'instances' at any time!
        {
            unlock_critical unlock;
            // start directly in the right mode: a stop/start right after the
            // first start does not always take (block lost when switching devices)
            int mode = x->block ? MT_MODE_NO_POINTER : 0;
            if (!s_dev_mode) s_dev_mode = new std::map<MTDeviceRef, int>;
            (*s_dev_mode)[dev] = mode;
            MTRegisterContactFrameCallback(dev, callback);
            MTDeviceStart(dev, mode);
        }
    }
    else {
        // If the device is already in the list, just add the fingerpinger instance
        // to its list of client devices.
        i->second.push_back(x);
        x->dev = dev;
    }
#ifdef DEBUG_INSTANCE_MAP
    print_instances(x);
#endif
}

static void multitouch_close_device(t_multitouch* x, MTDeviceRef dev)
{
    // NOTE: We assume that we are in critical section 0 when entering this function!
    
    x->dev = NULL;
    if (!dev) return;
    assert(instances);
    if (!instances) return;
    
    // Find this instance in the device map.
    InstanceMap::iterator i = instances->find(dev);
    assert(i != instances->end());
    
    if (i != instances->end()) {
        // Find this instance in the list of clients of the device.
        InstanceList& obs = i->second;
        InstanceList::iterator ob = std::find(obs.begin(), obs.end(), x);
        assert(ob != obs.end());
        
        if (ob != obs.end()) {
            if (obs.size() > 1) {
                // If other instances still use this device, just remove
                // the instance from the client list.
                obs.erase(ob);
            }
            else {
                // If this is the last instance still using this device, close
                // the device and remove it completely from the instance map.
                instances->erase(i);
                if (s_dev_mode) s_dev_mode->erase(dev);

                // Exit critical section during close to avoid potential deadlocks in callback;
                // WARNING: we must assume that all iterators become invalid at this point,
                // because another thread might modify 'instances' at any time!
                {
                    unlock_critical unlock;
                    MTRegisterContactFrameCallback(dev, NULL);
                    MTDeviceStop(dev);
                    MTDeviceRelease(dev);
                }
            }
        }
    }
#ifdef DEBUG_INSTANCE_MAP
    print_instances(x);
#endif
    if (instances->empty()) {
        delete instances;
        instances = NULL;
    }
}

// restart a device in another mode, if it is still open
static void restart_device(MTDeviceRef dev, int mode)
{
    {
        lock_critical lock;
        if (!instances || instances->find(dev) == instances->end()) return;
        if (!s_dev_mode) s_dev_mode = new std::map<MTDeviceRef, int>;
        std::map<MTDeviceRef, int>::iterator m = s_dev_mode->find(dev);
        if (m != s_dev_mode->end() && m->second == mode) return;   // already in that mode
        (*s_dev_mode)[dev] = mode;
    }
    MTDeviceStop(dev);
    MTDeviceStart(dev, mode);
}

static void multitouch_update_block(t_multitouch *x)
{
    bool want = x->block && x->dev;
    if (x->blocking && want && x->blocked_dev != x->dev) {
        // device changed while blocking: unregister the old one first
        x->block = 0; multitouch_update_block(x); x->block = 1;
    }
    if (want == x->blocking) return;
    if (want) {
        x->blocked_dev = x->dev;
        restart_device(x->dev, MT_MODE_NO_POINTER);
        uint64_t sender = sender_id_for_device(x->dev);
        for (int i = 0; i < MAX_BLOCKED; ++i) {
            MTDeviceRef expected = NULL;
            if (s_blocked_devs[i].compare_exchange_strong(expected, x->dev)) { s_blocked_senders[i] = sender; break; }
        }
        ++s_block_clients;
        if (!tap_start())
            object_warn((t_object*)x, "exclusive: cursor blocked, but clicks, scrolls and gestures may still pass: allow Max in System Settings > Privacy & Security > Accessibility, then restart Max");
    } else {
        for (int i = 0; i < MAX_BLOCKED; ++i) {
            if (s_blocked_devs[i].load() == x->blocked_dev) { s_blocked_senders[i] = 0; s_blocked_devs[i] = NULL; break; }
        }
        // give the pointer back if the device is still open (closing it does too),
        // unless another instance still wants this trackpad exclusive
        if (!device_blocked(x->blocked_dev)) restart_device(x->blocked_dev, 0);
        x->blocked_dev = NULL;
        s_fingers_down = 0;
        if (--s_block_clients <= 0) { s_block_clients = 0; tap_stop(); }
    }
    x->blocking = want;
}

static t_max_err multitouch_block_set(t_multitouch *x, void *attr, long ac, t_atom *av)
{
    if (ac && av) {
        long v = atom_getlong(av);
        x->block = v != 0;
    }
    multitouch_update_block(x);
    return MAX_ERR_NONE;
}

static t_symbol* device_name(MTDeviceRef dev)
{
    char buf[256] = "unknown device";
    io_service_t svc = MTDeviceGetService(dev);
    if (svc) {
        CFTypeRef p = IORegistryEntrySearchCFProperty(svc, kIOServicePlane, CFSTR("Product"), kCFAllocatorDefault,
                                                      kIORegistryIterateRecursively | kIORegistryIterateParents);
        if (p) {
            if (CFGetTypeID(p) == CFStringGetTypeID()) CFStringGetCString((CFStringRef)p, buf, sizeof(buf), kCFStringEncodingUTF8);
            CFRelease(p);
        }
    }
    return gensym(buf);
}

// getdevices: "clear", "append off", then "append <name>" for each device, so a
// umenu's item index is the number to send to the inlet (0 = off).
static void multitouch_getdevices(t_multitouch *x)
{
    t_atom a;
    outlet_anything(x->out_info, gensym("clear"), 0, NULL);
    atom_setsym(&a, gensym("off"));
    outlet_anything(x->out_info, gensym("append"), 1, &a);
    CFArrayRef devlist = MTDeviceCreateList();
    CFIndex cnt = CFArrayGetCount(devlist);
    for (CFIndex i = 0; i < cnt; ++i) {
        t_symbol* name = device_name((MTDeviceRef)CFArrayGetValueAtIndex(devlist, i));
        atom_setsym(&a, name);
        outlet_anything(x->out_info, gensym("append"), 1, &a);
    }
    CFRelease(devlist);
}

static void multitouch_in1(t_multitouch *x, long n);

// device <name>: open the first device whose name contains <name> (case-insensitive)
static void multitouch_device(t_multitouch *x, t_symbol *s, long argc, t_atom *argv)
{
    if (argc < 1) return;
    char want[256] = "";
    for (long i = 0; i < argc; ++i) {          // a name typed with spaces arrives as several atoms
        if (i) strncat(want, " ", sizeof(want) - strlen(want) - 1);
        // "Magic Trackpad 2": Max sends the 2 as a number, not as a symbol
        char word[256];
        switch (atom_gettype(argv + i)) {
            case A_LONG:  snprintf(word, sizeof(word), "%lld", (long long)atom_getlong(argv + i)); break;
            case A_FLOAT: snprintf(word, sizeof(word), "%g", (double)atom_getfloat(argv + i)); break;
            default:      snprintf(word, sizeof(word), "%s", atom_getsym(argv + i)->s_name); break;
        }
        strncat(want, word, sizeof(want) - strlen(want) - 1);
    }
    CFArrayRef devlist = MTDeviceCreateList();
    CFIndex cnt = CFArrayGetCount(devlist);
    long found = 0;
    for (CFIndex i = 0; i < cnt && !found; ++i)
        if (strcasestr(device_name((MTDeviceRef)CFArrayGetValueAtIndex(devlist, i))->s_name, want)) found = i + 1;
    CFRelease(devlist);
    if (found) multitouch_in1(x, found);
    else object_error((t_object*)x, "no multitouch device named \"%s\"", want);
}

static void multitouch_int(t_multitouch *x, long n) {
    if (n < 0) n = 0;
    lock_critical lock;
    if (x->dev) multitouch_close_device(x, x->dev);
    if (n) {
        CFArrayRef devlist = MTDeviceCreateList();
        CFIndex cnt = CFArrayGetCount(devlist);
        post( "fingerpinger: seen %d multitouch devices \n", cnt);
        if (cnt >= 1) {
            --n;
            if (n >= cnt) { n = cnt - 1; }
            post( "fingerpinger: opened multitouch device %d (%s)\n", n + 1,
                  device_name((MTDeviceRef)CFArrayGetValueAtIndex(devlist, n))->s_name);
            // MTDeviceCreateList returns new device objects at each call. Reuse
            // the one already opened by another instance for the same trackpad:
            // two clients on one trackpad don't mix, the exclusive mode of one
            // starves the other.
            MTDeviceRef dev = (MTDeviceRef)CFArrayGetValueAtIndex(devlist, n);
            uint64_t id = sender_id_for_device(dev);
            if (id && instances) {
                for (InstanceMap::iterator it = instances->begin(); it != instances->end(); ++it)
                    if (sender_id_for_device(it->first) == id) { dev = it->first; break; }
            }
            multitouch_open_device(x, dev);
        }
        CFRelease(devlist);
    }
}

static void multitouch_in1(t_multitouch *x, long n) {
    multitouch_int(x, n);
    multitouch_update_block(x);
}



//--------------------------------------------------------------------------
// - Object creation and setup
//--------------------------------------------------------------------------

int C74_EXPORT main(void){
    critical_new(&crit);
    
    
    t_class *c;
    
    c = class_new("fingerpinger", (method)multitouch_new, (method)multitouch_free, (long)sizeof(t_multitouch),
                  0L /* leave NULL!! */, A_GIMME, 0);
    
    class_addmethod(c, (method)multitouch_in1,            "int",        A_LONG, 0);

    class_addmethod(c, (method)multitouch_getdevices,     "getdevices", 0);
    class_addmethod(c, (method)multitouch_device,         "device",     A_GIMME, 0);
    CLASS_ATTR_LONG(c, "exclusive", 0, t_multitouch, block);
    CLASS_ATTR_STYLE_LABEL(c, "exclusive", 0, "onoff", "Exclusive: the system ignores this trackpad");
    CLASS_ATTR_ACCESSORS(c, "exclusive", NULL, multitouch_block_set);
    // old name, kept so existing patches still work
    CLASS_ATTR_LONG(c, "block", 0, t_multitouch, block);
    CLASS_ATTR_ACCESSORS(c, "block", NULL, multitouch_block_set);
    CLASS_ATTR_INVISIBLE(c, "block", 0);
    class_register(CLASS_BOX, c);
    s_multitouch_class = c;

    // post any important info to the max window when our object is loaded
    post("fingerpinger version 20270101 - (cc) 2017 [ a n y m a ], modified 2026 joe steccato, modified 2027 Mathieu Chamagne",0);
    return 1;
}

//--------------------------------------------------------------------------
// - Object creation
//--------------------------------------------------------------------------

void *multitouch_new(t_symbol *s, long argc, t_atom *argv)
{
    t_multitouch *x ;
    
    x = (t_multitouch *)object_alloc(s_multitouch_class);

    x->out_info = outlet_new(x, NULL);    // created first: rightmost outlet
    x->out_bang = listout(x);
    x->out_list = bangout(x);
    x->dev = NULL;
    x->evt_qelem = qelem_new(x, (method)multitouch_output);
    x->evts = new FingerQueue;
    x->block = 0;
    x->blocking = false;
    x->blocked_dev = NULL;
    attr_args_process(x, argc, argv);

    return x;                                                    // return a reference to the object instance
}



//--------------------------------------------------------------------------
// - Object destruction
//--------------------------------------------------------------------------

static void multitouch_free(t_multitouch *x)
{
    multitouch_in1(x, 0);                                        // make sure callback is released (and cursor unblocked) before deleting the object
    delete x->evts;
    qelem_free(x->evt_qelem);
}





