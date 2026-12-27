// This fixture implements the real control-request selector without using a device.
#import <Foundation/Foundation.h>
#import <IOUSBHost/IOUSBHost.h>

@interface UsbProbe : NSObject
@end

static NSTimeInterval timeoutSeconds;
static int destroyed;

@implementation UsbProbe
- (BOOL)sendDeviceRequest:(IOUSBDeviceRequest)request
                     data:(NSMutableData *)data
         bytesTransferred:(NSUInteger *)transferred
        completionTimeout:(NSTimeInterval)timeout
                    error:(NSError **)error {
    timeoutSeconds = timeout;
    if (request.wLength != data.length || !transferred) return NO;
    if (request.bRequest == 2) {
        *transferred = NSUIntegerMax;
        return YES;
    }
    if (request.bRequest == 3) {
        if (error) *error = [NSError errorWithDomain:@"teyra.usb" code:5
            userInfo:@{NSLocalizedDescriptionKey: @"Transfer timed out"}];
        return NO;
    }
    if (request.wIndex != 4 || request.wValue != 0x4321 || request.bRequest != 1) return NO;
    if (request.bmRequestType & 0x80) {
        memset(data.mutableBytes, 0x5a, data.length);
    } else if (data.length && ((const uint8_t *)data.bytes)[0] != 0x3c) {
        return NO;
    }
    *transferred = data.length;
    return YES;
}
- (void)destroy { destroyed++; }
@end

void *fakeUsbDevice(void) { return (__bridge_retained void *)[UsbProbe new]; }
int usbTimeoutMillis(void) { return (int)(timeoutSeconds * 1000.0 + 0.5); }
int usbDestroyed(void) { return destroyed; }
