package io.usblink.mobile;

import java.io.IOException;

enum SharingMode {
    AUTO("auto"), LAN("lan");
    final String value;
    SharingMode(String value){this.value=value;}
    static SharingMode parse(Object value)throws IOException {
        if("auto".equals(value))return AUTO;
        if("lan".equals(value))return LAN;
        throw new IOException("共享方式无效，请选择自动或仅局域网");
    }
}
