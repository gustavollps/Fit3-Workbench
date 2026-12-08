FROM ubuntu:22.04@sha256:f64b2ffc2f10ab8f8505aa56b2664bd846cbb9df87c7e2532e30f7667021c0e6
ARG DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates curl unzip git openjdk-17-jdk-headless python3 python3-pip make gcc gcc-arm-none-eabi binutils-arm-none-eabi libnewlib-arm-none-eabi && rm -rf /var/lib/apt/lists/*
ARG GRADLE_VERSION=8.9
ARG GRADLE_SHA256=d725d707bfabd4dfdc958c624003b3c80accc03f7037b5122c4b1d0ef15cecab
RUN curl -fsSL https://services.gradle.org/distributions/gradle-${GRADLE_VERSION}-bin.zip -o /tmp/gradle.zip && echo "${GRADLE_SHA256}  /tmp/gradle.zip" | sha256sum -c - && unzip -q /tmp/gradle.zip -d /opt && rm /tmp/gradle.zip
ENV JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64 ANDROID_HOME=/opt/android-sdk ANDROID_SDK_ROOT=/opt/android-sdk GRADLE_USER_HOME=/workspace/.cache/gradle
ENV PATH=/opt/gradle-8.9/bin:/opt/android-sdk/cmdline-tools/latest/bin:/opt/android-sdk/platform-tools:${PATH}
ARG ANDROID_TOOLS_VERSION=11076708
ARG ANDROID_TOOLS_SHA256=2d2d50857e4eb553af5a6dc3ad507a17adf43d115264b1afc116f95c92e5e258
RUN curl -fsSL https://dl.google.com/android/repository/commandlinetools-linux-${ANDROID_TOOLS_VERSION}_latest.zip -o /tmp/android-tools.zip && echo "${ANDROID_TOOLS_SHA256}  /tmp/android-tools.zip" | sha256sum -c - && mkdir -p ${ANDROID_HOME}/cmdline-tools && unzip -q /tmp/android-tools.zip -d /tmp/sdk && mv /tmp/sdk/cmdline-tools ${ANDROID_HOME}/cmdline-tools/latest && rm -rf /tmp/sdk /tmp/android-tools.zip && yes | sdkmanager --licenses >/dev/null && sdkmanager 'platforms;android-35' 'build-tools;35.0.0' 'ndk;27.2.12479018' 'cmake;3.22.1' && chmod -R a+rX ${ANDROID_HOME}
ARG FIT3_TOOLKIT_REV=c9ecea8a3278553c3e768d648dc090fc4725de4f
RUN git init /opt/fit3-toolkit && git -C /opt/fit3-toolkit remote add origin https://github.com/yksen/fit3-toolkit.git && git -C /opt/fit3-toolkit fetch --depth=1 origin ${FIT3_TOOLKIT_REV} && git -C /opt/fit3-toolkit checkout --detach FETCH_HEAD && test "$(git -C /opt/fit3-toolkit rev-parse HEAD)" = "${FIT3_TOOLKIT_REV}"
RUN git config --system --add safe.directory /opt/fit3-toolkit && pip3 install --no-cache-dir numpy==2.2.6 Pillow==11.2.1
COPY android/ /tmp/android-smoke/
COPY watch/codec-study/third_party/opus-1.6.1/ /tmp/watch/codec-study/third_party/opus-1.6.1/
COPY watch/codec-study/opus_config/ /tmp/watch/codec-study/opus_config/
COPY watch/notice.h /tmp/watch/notice.h
COPY watch/tests/musiclists_interop.hex /tmp/watch/tests/musiclists_interop.hex
RUN GRADLE_USER_HOME=/opt/gradle-seed gradle -p /tmp/android-smoke --no-daemon --max-workers=2 testDebugUnitTest assembleDebug && rm -rf /tmp/android-smoke /tmp/watch /root/.android && chmod -R a+rX /opt/gradle-seed
RUN apt-get update && apt-get install -y --no-install-recommends libc6-dev && rm -rf /var/lib/apt/lists/*
COPY scripts/container-entrypoint /usr/local/bin/fit3-entrypoint
ENTRYPOINT ["fit3-entrypoint"]
WORKDIR /workspace
CMD ["bash"]
