## Tools 

This folder contains a bunch of sample apps to test the core of the AudioEnlightenment decoder.

### mp3decode

Literally does what it says... it takes a mp3 file and decodes it into a (basic) wav file. 

It works as a simple demonstrator streaming MP3 file data into a 16 KB buffer, sets up the `mpegaudioframeextractor` using `extractor.setData()` then loops pulling out frames using `extractor.syncNextFrame()`. Once the data is used up and `syncNextFrame()` returns `SyncStatus_NeedMoreData` then we use `extractor.getBytesConsumed()` for single-pass buffer compaction, then read more data in a loop until the EOF. The tool also takes care of writing a 44-byte WAV header patched with final sample rate and sample count at the end.

