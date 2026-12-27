-keep class com.github.luben.zstd.** { *; }
# The compositor calls Kotlin methods by name from Rust, including callbacks.
-keep class me.phie.tawc.compositor.NativeBridge { *; }
-keepclasseswithmembernames,includedescriptorclasses class * {
    native <methods>;
}
