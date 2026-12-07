DRAGONS, DRAGONS, DRAGONS: THE ANDROID APP
==========================================

This folder holds what GitHub needs to build the website as a real Android app.
You never have to run anything here yourself: every time version.json changes
(or this folder changes), GitHub builds a new app file and publishes it at

    https://github.com/<you>/<repository>/releases/latest/download/dragons.apk

The app uses the same index.html as the website, plus two things a website can't do:
  - keep recording your hiking track with the screen off (a notification shows while it records)
  - save GPX files through Android's share menu

Files:
  package.json            which app tools and add-ons to use (Capacitor 7)
  capacitor.config.json   the app's name and settings
  signing.keystore        the key every build is signed with, so new versions install over old ones.
                          It is in a public repository, so treat it as a convenience key for family
                          use, not a secret.
The build steps themselves are in .github/workflows/build-android.yml.
