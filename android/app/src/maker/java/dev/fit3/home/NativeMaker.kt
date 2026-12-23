package dev.fit3.home

/** JNI into libfit3maker.so, which links libunicorn.so (cpp/maker_jni.c). */
object NativeMaker {
    init { System.loadLibrary("unicorn"); System.loadLibrary("fit3maker") }
    /** One line: result code, loop counter, seconds and MIPS. */
    external fun selfTest(): String
}
