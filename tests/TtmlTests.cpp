// media3's TtmlParserTest over its sample files (media/ttml).
#include "Check.h"
#include "kiln/media/Ttml.h"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <vector>

using namespace kiln::media;
using kiln::text::AnnotatedString;
using kiln::text::SpanStyle;

namespace {
    constexpr std::string_view kBitmapPercentageRegion = R"ttml(<tt xmlns="http://www.w3.org/ns/ttml" xmlns:ttm="http://www.w3.org/ns/ttml#metadata" xmlns:tts="http://www.w3.org/ns/ttml#styling" xmlns:smpte="http://www.smpte-ra.org/schemas/2052-1/2010/smpte-tt" xml:lang="eng">
    <head>
        <metadata>
            <smpte:image imagetype="PNG" encoding="Base64" xml:id="img_0">
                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
            </smpte:image>
            <smpte:image imagetype="PNG" encoding="Base64" xml:id="img_1">
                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
            </smpte:image>
        </metadata>
        <styling>
            <style/>
        </styling>
        <layout>
            <region xml:id="region_0" tts:extent="51% 12%" tts:origin="24% 78%"/>
            <region xml:id="region_1" tts:extent="57% 6%" tts:origin="21% 85%"/>
            <region xml:id="region_2" tts:extent="51% 12%" tts:origin="-24.2% 28.5%"/>
            <region xml:id="region_3" tts:extent="57% 6%" tts:origin="21% +35%"/>
        </layout>
    </head>
    <body>
        <div begin="00:00:00.200" end="00:00:03.000" region="region_2" smpte:backgroundImage="#img_0"/>
        <div begin="00:00:03.200" end="00:00:06.937" region="region_3" smpte:backgroundImage="#img_1"/>
        <div begin="00:00:07.200" end="00:59:03.000" region="region_2" smpte:backgroundImage="#img_0"/>
    </body>
</tt>
)ttml";
    constexpr std::string_view kBitmapPixelRegion = R"ttml(<tt xmlns="http://www.w3.org/ns/ttml" xmlns:ttm="http://www.w3.org/ns/ttml#metadata" xmlns:tts="http://www.w3.org/ns/ttml#styling" xmlns:smpte="http://www.smpte-ra.org/schemas/2052-1/2010/smpte-tt" xml:lang="eng" tts:extent="1280px 720px">
    <head>
        <metadata>
            <smpte:image imagetype="PNG" encoding="Base64" xml:id="img_0">
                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
            </smpte:image>
            <smpte:image imagetype="PNG" encoding="Base64" xml:id="img_1">
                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
            </smpte:image>
        </metadata>
        <styling>
            <style/>
        </styling>
        <layout>
            <region xml:id="region_0" tts:extent="653px 86px" tts:origin="-307px 562px"/>
            <region xml:id="region_1" tts:extent="730px 43px" tts:origin="269px +612px"/>
        </layout>
    </head>
    <body>
        <div begin="00:00:00.200" end="00:00:03.000" region="region_0" smpte:backgroundImage="#img_0"/>
        <div begin="00:00:03.200" end="00:00:06.937" region="region_1" smpte:backgroundImage="#img_1"/>
    </body>
</tt>
)ttml";
    constexpr std::string_view kBitmapUnsupportedRegion = R"ttml(<tt xmlns="http://www.w3.org/ns/ttml" xmlns:ttm="http://www.w3.org/ns/ttml#metadata" xmlns:tts="http://www.w3.org/ns/ttml#styling" xmlns:smpte="http://www.smpte-ra.org/schemas/2052-1/2010/smpte-tt" xml:lang="eng">
    <head>
        <metadata>
            <smpte:image imagetype="PNG" encoding="Base64" xml:id="img_0">
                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
            </smpte:image>
            <smpte:image imagetype="PNG" encoding="Base64" xml:id="img_1">
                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
            </smpte:image>
        </metadata>
        <styling>
            <style/>
        </styling>
        <layout>
            <region xml:id="region_0" tts:extent="653px 86px" tts:origin="307px 562px"/>
            <region xml:id="region_1" tts:extent="730px 43px" tts:origin="269px 612px"/>
        </layout>
    </head>
    <body>
        <div begin="00:00:00.200" end="00:00:03.000" region="region_0" smpte:backgroundImage="#img_0"/>
        <div begin="00:00:03.200" end="00:00:06.937" region="region_1" smpte:backgroundImage="#img_1"/>
    </body>
</tt>
)ttml";
    constexpr std::string_view kChainMultipleStyles = R"ttml(<tt xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata"
    xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
    xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
    xmlns="http://www.w3.org/ns/ttml">
  <head>
    <styling>
      <style id="s0"
        tts:backgroundColor="blue"
        tts:color="black"
        tts:fontWeight="bold" />
      <style id="s1"
        tts:backgroundColor="black"
        tts:color="red"
        tts:fontFamily="sansSerif"
        tts:fontStyle="italic"
        tts:textDecoration="lineThrough" />
      <!-- multiple ids defined -->
      <style style="s0 s1" id="s2"
        tts:fontFamily="serif"
        tts:backgroundColor="red" />
      <style style="s1 s0" id="s3"
        tts:fontFamily="serif"
        tts:backgroundColor="red" />
    </styling>
  </head>
  <body>
    <div>
      <p style="s2" begin="10s" end="18s">text 1</p>
    </div>
    <div>
      <p style="s3" begin="20s" end="28s">text 2</p>
    </div>
  </body>
</tt>
)ttml";
    constexpr std::string_view kFallbackDisplayAlignFromStyle = R"ttml(<tt xmlns="http://www.w3.org/ns/ttml"
  xmlns:tts="http://www.w3.org/2006/10/ttaf1#style">
  <head>
    <styling>
      <style xml:id="style1" />
      <style xml:id="style2" tts:displayAlign="before"/>
      <style xml:id="style3" tts:displayAlign="center"/>
      <style xml:id="style4" tts:displayAlign="after"/>
      <style xml:id="style5" style="style4"/>
    </styling>
    <layout>
      <region xml:id="region1" style="style1" />
      <region xml:id="region2" style="style2" />
      <region xml:id="region3" style="style3" />
      <region xml:id="region4" style="style4" />
      <region xml:id="region5" style="style5" />
    </layout>
  </head>
  <body>
      <div>
        <p begin="2s" end="4s" region="region1">text 1</p>
        <p begin="4s" end="6s" region="region2">text 2</p>
        <p begin="8s" end="10s" region="region3">text 3</p>
        <p begin="10s" end="12s" region="region4">text 4</p>
        <p begin="12s" end="14s" region="region5">text 5</p>
      </div>
  </body>
</tt>
)ttml";
    constexpr std::string_view kFontSize = R"ttml(<tt xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata"
    xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
    xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
    xmlns="http://www.w3.org/ns/ttml">
  <body>
    <div>
      <p begin="10s" end="18s" tts:fontSize="32px">text 1</p>
    </div>
    <div>
      <p begin="20s" end="28s" tts:fontSize="2.2em">text 2</p>
    </div>
    <div>
      <p begin="30s" end="38s" tts:fontSize="150%">text 3</p>
    </div>
    <div>
      <p begin="40s" end="48s" tts:fontSize="32px 16px">two values</p>
    </div>
    <div>
      <p begin="50s" end="58s" tts:fontSize=".5em">leading dot</p>
    </div>
  </body>
</tt>
)ttml";
    constexpr std::string_view kFontSizeEmpty = R"ttml(<tt xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata"
    xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
    xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
    xmlns="http://www.w3.org/ns/ttml">
  <body>
    <div>
      <p begin="10s" end="18s" tts:fontSize="">empty</p>
    </div>
  </body>
</tt>
)ttml";
    constexpr std::string_view kFontSizeInvalid = R"ttml(<tt xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata"
    xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
    xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
    xmlns="http://www.w3.org/ns/ttml">
  <body>
    <div>
      <p begin="10s" end="18s" tts:fontSize="px">invalid</p>
    </div>
    <div>
      <p begin="20s" end="28s" tts:fontSize="12px 10px 9px">invalid</p>
    </div>
    <div>
      <p begin="30s" end="38s" tts:fontSize="1.em">invalid dot</p>
    </div>
  </body>
</tt>
)ttml";
    constexpr std::string_view kFontSizeNoUnit = R"ttml(<tt xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata"
    xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
    xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
    xmlns="http://www.w3.org/ns/ttml">
  <body>
    <div>
      <p begin="10s" end="18s" tts:fontSize="32">no unit</p>
    </div>
  </body>
</tt>
)ttml";
    constexpr std::string_view kFrameRate = R"ttml(<tt xmlns="http://www.w3.org/ns/ttml"
    xmlns:ttp="http://www.w3.org/ns/ttml#parameter"
    ttp:frameRate="50"
    ttp:frameRateMultiplier="1000 1001"
    ttp:tickRate="100">
    <head>
        <styling>
        </styling>
    </head>
    <body>
        <div>
            <p begin="100t" end="101t">text 1</p>
        </div>
        <div>
            <p begin="50000f" end="100000f">text 2</p>
        </div>
    </body>
</tt>
)ttml";
    constexpr std::string_view kInheritAndOverrideStyle = R"ttml(<tt xmlns="http://www.w3.org/ns/ttml"
    xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
    xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
    xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata">
<head>
    <styling>
        <style id="default-style"
          tts:fontSize="75%"/>
        <style id="s0"
            tts:fontWeight="bold"
            tts:fontStyle="italic"
            tts:fontFamily="serif"
            tts:textDecoration="underline"
            tts:backgroundColor="blue"
            tts:color="yellow"
            tts:fontSize="200%"/>
    </styling>
</head>
<body style="default-style">
    <div>
        <p style="s0" begin="10s" end="18s">default + s0 styles</p>
    </div>
    <div>
        <p style="s0" begin="20s" end="28s"
            tts:fontWeight="normal"
            tts:fontFamily="sansSerif"
            tts:backgroundColor="red"
            tts:color="yellow"
            tts:fontSize="120%"
            >default + s0 + overrides</p>
    </div>
        <div>
            <p begin="30s" end="38s">default styling only</p>
        </div>
    </body>
</tt>
)ttml";
    constexpr std::string_view kInheritBeginFromDiv = R"ttml(<tt xmlns="http://www.w3.org/ns/ttml"
    xmlns:ttm="http://www.w3.org/ns/ttml#metadata"
    xmlns:ttp="http://www.w3.org/ns/ttml#parameter"
    xmlns:tts="http://www.w3.org/ns/ttml#styling"
    ttp:contentProfiles="http://www.w3.org/ns/ttml/profile/imsc1.1/text"
    xml:lang="en">
  <head>
    <styling>
      <style xml:id="style.center" tts:color="white" tts:textAlign="center"/>
    </styling>
    <layout>
      <region xml:id="region.bottomCenter" tts:origin="10% 80%" tts:extent="80% 15%"/>
    </layout>
  </head>
  <body>
    <div>
      <!-- <p> with no timing of its own inside a timed <div>: it uses the div's begin/end -->
      <div xml:id="d0" style="style.center" begin="00:01:09.583" end="00:01:11.125">
        <p region="region.bottomCenter">Lara.</p>
      </div>
      <div xml:id="d1" style="style.center" begin="00:01:12.000" end="00:01:14.500">
        <p region="region.bottomCenter">Stil.</p>
      </div>
      <!-- <p> with its own begin/end inside a timed <div>: its times are relative to the div -->
      <div begin="00:02:00.000" end="00:02:30.000">
        <p begin="00:00:02.000" end="00:00:05.000">offset</p>
      </div>
      <!-- <p> with only dur inside a timed <div>: end = the div's start + dur -->
      <div begin="00:03:00.000" end="00:03:30.000">
        <p dur="00:00:04.000">dur</p>
      </div>
    </div>
    <!-- nested timed <div>s: the begin offsets add up -->
    <div begin="00:04:00.000">
      <div begin="00:00:02.000" end="00:00:05.000">
        <p>nested</p>
      </div>
    </div>
    <!-- <p> with its own begin/end under an untimed <div>: timed directly, nothing to inherit -->
    <div>
      <p begin="00:05:00.000" end="00:05:02.000">bare</p>
    </div>
  </body>
</tt>
)ttml";
    constexpr std::string_view kInheritGlobalAndParent = R"ttml(<tt xmlns="http://www.w3.org/ns/ttml"
    xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
    xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
    xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata">
    <head>
        <styling>
            <style id="s0"
                tts:fontWeight="bold"
                tts:fontStyle="italic"
                tts:fontFamily="serif"
                tts:textDecoration="underline"
                tts:backgroundColor="blue"
                tts:color="yellow"/>
        </styling>
    </head>
    <body>
        <div tts:fontWeight="normal"
            tts:fontStyle="normal"
            tts:fontFamily="sansSerif"
            tts:textDecoration="lineThrough"
            tts:backgroundColor="red"
            tts:color="lime">
            <p begin="10s" end="18s">text 1</p>
        </div>
        <div tts:fontWeight="normal"
            tts:fontStyle="normal"
            tts:fontFamily="sansSerif"
            tts:textDecoration="lineThrough"
            tts:backgroundColor="red"
            tts:color="lime">
            <p style="s0" begin="20s" end="28s">text 2</p>
        </div>
    </body>
</tt>
)ttml";
    constexpr std::string_view kInheritMultipleStyles = R"ttml(<tt xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata"
    xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
    xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
    xmlns="http://www.w3.org/ns/ttml">
  <head>
    <styling>
      <style id="s0"
        tts:backgroundColor="blue"
        tts:color="black"
        tts:fontWeight="bold" />
      <style id="s1"
        tts:backgroundColor="black"
        tts:color="red"
        tts:fontFamily="sansSerif"
        tts:fontStyle="italic"
        tts:textDecoration="lineThrough" />
      <style id="s2"
        tts:backgroundColor="red" />
      <style id="s3"
        tts:backgroundColor="green"
        tts:textDecoration="lineThrough" />
    </styling>
  </head>
  <body>
    <div>
      <p style="s0 s1" begin="10s" end="18s" tts:color="yellow">text 1</p>
    </div>
    <div>
      <p style="s0 s1" begin="20s" end="28s">text 2</p>
    </div>
    <div tts:color="yellow" tts:textDecoration="underline" tts:fontStyle="italic" tts:fontFamily="sansSerifInline">
      <p style="s2                           s3" begin="30s" end="38s">text 2.5</p>
    </div>
    <div>
      <!-- empty style attribute -->
      <p style=" " begin="40s" end="48s">text 3</p>
    </div>
    <div>
      <p style="not_existing" begin="50s" end="58s">text 4</p>
    </div>
    <div>
      <p style="not_existing s2" begin="60s" end="68s">text 5</p>
    </div>
  </body>
</tt>
)ttml";
    constexpr std::string_view kInheritRegionAttributesFromStyle = R"ttml(<tt xmlns="http://www.w3.org/ns/ttml"
  xmlns:tts="http://www.w3.org/2006/10/ttaf1#style">
  <head>
    <styling>
      <style xml:id="style1" tts:extent="20% 20%" />
      <style xml:id="style2" tts:origin="30% 30%" />
      <style xml:id="style3" style="style1 style2" />
    </styling>
    <layout>
      <region xml:id="region1" style="style1" tts:origin="10% 10%"  />
      <region xml:id="region2" style="style2" tts:extent="40% 40%" />
      <region xml:id="region3" style="style3" />
    </layout>
  </head>
  <body>
      <div>
        <p begin="2s" end="4s" region="region1">text 1</p>
        <p begin="4s" end="6s" region="region2">text 2</p>
        <p begin="8s" end="10s" region="region3">text 3</p>
      </div>
  </body>
</tt>
)ttml";
    constexpr std::string_view kInheritStyle = R"ttml(<tt xmlns="http://www.w3.org/ns/ttml"
    xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
    xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
    xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata">
    <head>
        <styling>
            <style id="s0"
                tts:fontWeight="bold"
                tts:fontStyle="italic"
                tts:fontFamily="serif"
                tts:textDecoration="underline"
                tts:backgroundColor="blue"
                tts:color="yellow"/>
        </styling>
    </head>
    <body>
        <div>
            <p style="s0" begin="10s" end="18s">text 1</p>
        </div>
    </body>
</tt>
)ttml";
    constexpr std::string_view kInlineStyleAttributes = R"ttml(<tt xmlns="http://www.w3.org/ns/ttml"
    xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
    xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
    xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata">
    <body>
        <div>
            <p begin="10s" end="18s"
                tts:fontWeight="bold"
                tts:fontStyle="italic"
                tts:fontFamily="serif"
                tts:textDecoration="underline"
                tts:backgroundColor="blue"
                tts:color="yellow">text 1</p>
        </div>
        <div tts:fontWeight="normal"
            tts:fontStyle="italic"
            tts:fontFamily="sansSerif"
            tts:textDecoration="lineThrough"
            tts:backgroundColor="cyan"
            tts:color="lime">
            <p begin="20s" end="28s">text 2</p>
        </div>
    </body>
</tt>
)ttml";
    constexpr std::string_view kMultiRowAlign = R"ttml(<tt xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata"
  xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
  xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
  xmlns="http://www.w3.org/ns/ttml"
  xmlns:ebutts="urn:ebu:tt:style" >
  <head>
    <region xml:id="region_tbrl" tts:extent="80.000% 80.000%" tts:origin="10.000% 10.000%" tts:writingMode="tbrl"/>
    <region xml:id="region_tblr" tts:extent="80.000% 80.000%" tts:origin="10.000% 10.000%" tts:writingMode="tblr"/>
    <region xml:id="region_lr" tts:extent="80.000% 80.000%" tts:origin="10.000% 10.000%" tts:writingMode="lr"/>
  </head>
  <body>
    <div>
      <p begin="10s" end="18s" region="region_lr" ebutts:multiRowAlign="start">multi row<br/>align start</p>
    </div>
    <div>
      <p begin="20s" end="28s" region="region_tblr" ebutts:multiRowAlign="center">multi row<br/>align center</p>
    </div>
    <div>
      <p begin="30s" end="38s" region="region_tbrl" ebutts:multiRowAlign="end">multi row<br/>align end</p>
    </div>
    <div>
      <p begin="40s" end="48s" region="region_lr" ebutts:multiRowAlign="left">multi row<br/>align left</p>
    </div>
    <div>
      <p begin="50s" end="58s" region="region_lr" ebutts:multiRowAlign="right">multi row<br/>align right</p>
    </div>
    <div>
      <p begin="60s" end="68s" region="region_lr">no multi row<br/>align</p>
    </div>
    <div>
      <p begin="70s" end="78s" region="region_lr"><span ebutts:multiRowAlign="end">align set on<br/>span (invalid)</span></p>
    </div>
  </body>
</tt>
)ttml";
    constexpr std::string_view kMultipleRegions = R"ttml(<tt xmlns="http://www.w3.org/ns/ttml"
    xmlns:id="http://www.w3.org/XML/1998/namespace"
    xmlns:ttp="http://www.w3.org/ns/ttml#parameter"
    xmlns:tts="http://www.w3.org/ns/ttml#styling"
    xmlns:ttm="http://www.w3.org/ns/ttml#metadata">
    <head>
        <layout>
            <region xml:id="region1" ttm:origin="10% 10%" extent="20% 20%"/>
            <region xml:id="region2" ttm:origin="40% 40%" extent="20% 20%"/>
            <region xml:id="region3" ttm:origin="10% 80%"/>
            <region xml:id="region4" ttm:origin="60% 10%" extent="20% 20%"/>
            <region xml:id="ultimate" ttm:origin="45% 45%" extent="35% 35%"/>
        </layout>
    </head>
    <body>
        <div>
            <p begin="1s" end="4s" region="region1">lorem</p>
            <p begin="5s" end="8s" region="region2">ipsum</p>
            <p begin="9s" end="18s" region="region3">dolor</p>
            <p begin="1s" end="4s" region="region4">amet</p>
        </div>
        <div region="ultimate">
            <p begin="21s" end="34s">They first said this</p>
            <p begin="25s" end="34s">Then this</p>
            <p begin="29s" end="34s">Finally this</p>
        </div>
    </body>
</tt>
)ttml";
    constexpr std::string_view kNoUnderlineLinethrough = R"ttml(<tt xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata"
    xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
    xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
    xmlns="http://www.w3.org/ns/ttml">
  <head>
    <styling>
      <style id="s0"
        tts:textDecoration="underline"/>
      <style id="s1"
        tts:textDecoration="lineThrough"/>
    </styling>
  </head>
  <body>
    <div>
      <p style="s0" begin="10s" end="18s" tts:textDecoration="noUnderline">text 1</p>
    </div>
    <div>
      <p style="s1" begin="20s" end="28s" tts:textDecoration="noLineThrough">text 2</p>
    </div>
  </body>
</tt>
)ttml";
    constexpr std::string_view kOverlappingTimes = R"ttml(<!--
  ~ Copyright 2023 The Android Open Source Project
  ~
  ~ Licensed under the Apache License, Version 2.0 (the "License");
  ~ you may not use this file except in compliance with the License.
  ~ You may obtain a copy of the License at
  ~
  ~      https://www.apache.org/licenses/LICENSE-2.0
  ~
  ~ Unless required by applicable law or agreed to in writing, software
  ~ distributed under the License is distributed on an "AS IS" BASIS,
  ~ WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
  ~ See the License for the specific language governing permissions and
  ~ limitations under the License.
  -->
<tt xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata"
  xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
  xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
  xmlns="http://www.w3.org/ns/ttml">
  <body>
    <div>
      <p begin="10s" end="25s">cue 1</p>
    </div>
    <div>
      <p begin="15s" end="20s">cue 2: nested inside cue 1</p>
    </div>
    <div>
      <p begin="16s" end="28s">cue 3: overlaps with cue 2</p>
    </div>
  </body>
</tt>
)ttml";
    constexpr std::string_view kRubies = R"ttml(<tt xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata"
    xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
    xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
    xmlns="http://www.w3.org/ns/ttml">
  <head>
    <styling>
      <style id="cont" tts:ruby="container" />
      <style id="base" tts:ruby="base" />
      <style id="text" tts:ruby="text" />
      <style id="cont-with-pos-before" tts:ruby="container" tts:rubyPosition="before" />
      <style id="text-with-pos-after" tts:ruby="text" tts:rubyPosition="after" />
    </styling>
  </head>
  <body>
    <div>
      <!-- Base before and after text, one with explicit position -->
      <p begin="10s" end="18s">
        Cue with
        <span tts:ruby="container" tts:rubyPosition="before">
          <span tts:ruby="base">annotated</span>
          <span tts:ruby="text">1st rubies</span>
        </span>
        <span tts:ruby="container">
          <span tts:ruby="text">2nd rubies</span>
          <span tts:ruby="base">text</span>.
        </span>
      </p>
    </div>
    <div>
      <!-- Delimiter (parenthetical) text is stripped -->
      <p begin="20s" end="28s">
        Cue with
        <span tts:ruby="container">
          <span tts:ruby="text">rubies</span>
          <span tts:ruby="base">annotated</span>
          <span tts:ruby="delimiter">alt-text</span>
        </span>
        text.
      </p>
    </div>
    <div>
      <!-- ruby info in style block -->
      <p begin="30s" end="38s">
        Cue with
        <span style="cont">
          <span style="base">annotated</span>
          <span style="text">rubies</span>
          text.
        </span>
      </p>
    </div>
    <div>
      <!-- No text section -> no span -->
      <p begin="40s" end="48s">
        Cue with
        <span tts:ruby="container" tts:rubyPosition="before">
          <span tts:ruby="base">annotated</span>
        </span>
        text.
      </p>
    </div>
    <div>
      <!-- No base section -> text still stripped-->
      <p begin="50s" end="58s">
        Cue with
        <span tts:ruby="container" tts:rubyPosition="before">
          <span tts:ruby="text">rubies</span>
        </span>
        text.
      </p>
    </div>
    <div>
      <!-- No container section -> text still stripped-->
      <p begin="60s" end="68s">
        Cue with
        <span tts:ruby="text">rubies</span>
        <span tts:ruby="base">annotated</span>
        text.
      </p>
    </div>
    <div>
      <!-- ruby info in style block and ruby position in contpos -->
      <p begin="70s" end="78s">
        Cue with
        <span style="cont-with-pos-before">
          <span style="base">annotated</span>
          <span style="text">rubies</span>
          text.
        </span>
      </p>
    </div>
    <div>
      <!-- ruby info and position in style block for base and text -->
      <p begin="80s" end="88s">
        Cue with
        <span style="cont-with-pos-before">
          <span style="base">annotated</span>
          <span style="text-with-pos-after">rubies</span>
          text.
        </span>
      </p>
    </div>
  </body>
</tt>
)ttml";
    constexpr std::string_view kShear = R"ttml(<tt xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata"
  xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
  xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
  xmlns="http://www.w3.org/ns/ttml"
  xmlns="http://www.w3.org/2006/10/ttaf1">
  <body>
    <div>
      <p begin="10s" end="18s" tts:shear="0%">0%</p>
    </div>
    <div>
      <p begin="20s" end="28s" tts:shear="16.67%">16.67%</p>
    </div>
    <div>
      <p begin="30s" end="38s" tts:shear="-16.67%">-16.67%</p>
    </div>
    <div>
      <p begin="40s" end="48s" tts:shear="+16.67%">+16.67%</p>
    </div>
    <div>
      <p begin="50s" end="58s" tts:shear="+25%">+25%</p>
    </div>
    <div>
      <p begin="60s" end="68s" tts:shear="Invalid">Invalid</p>
    </div>
    <div>
      <p begin="70s" end="78s" tts:shear="101.01%">100.01%</p>
    </div>
    <div>
      <p begin="80s" end="88s" tts:shear="-101.1%">-101.1%</p>
    </div>
  </body>
</tt>
)ttml";
    constexpr std::string_view kSimple = R"ttml(<!--
  ~ Copyright 2023 The Android Open Source Project
  ~
  ~ Licensed under the Apache License, Version 2.0 (the "License");
  ~ you may not use this file except in compliance with the License.
  ~ You may obtain a copy of the License at
  ~
  ~      https://www.apache.org/licenses/LICENSE-2.0
  ~
  ~ Unless required by applicable law or agreed to in writing, software
  ~ distributed under the License is distributed on an "AS IS" BASIS,
  ~ WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
  ~ See the License for the specific language governing permissions and
  ~ limitations under the License.
  -->
<tt xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata"
  xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
  xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
  xmlns="http://www.w3.org/ns/ttml">
  <body>
    <div>
      <p begin="10s" end="18s">cue 1</p>
    </div>
    <div>
      <p begin="20s" end="28s">cue 2</p>
    </div>
    <div>
      <p begin="30s" end="38s">cue 3</p>
    </div>
  </body>
</tt>
)ttml";
    constexpr std::string_view kTextAlign = R"ttml(<tt xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata"
    xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
    xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
    xmlns="http://www.w3.org/ns/ttml">
  <body>
    <div>
      <p begin="10s" end="18s" tts:textAlign="start">Start alignment</p>
    </div>
    <div>
      <p begin="20s" end="28s" tts:textAlign="left">Left alignment</p>
    </div>
    <div>
      <p begin="30s" end="38s" tts:textAlign="center">Center alignment</p>
    </div>
    <div>
      <p begin="40s" end="48s" tts:textAlign="right">Right alignment</p>
    </div>
    <div>
      <p begin="50s" end="58s" tts:textAlign="end">End alignment</p>
    </div>
    <div>
      <p begin="60s" end="68s" tts:textAlign="justify">Justify alignment (unsupported)</p>
    </div>
    <div>
      <p begin="70s" end="78s">No textAlign property</p>
    </div>
    <div>
      <p begin="80s" end="88s" tts:textAlign="start"><span tts:fontSize="50%">Ancestor start</span> alignment</p>
    </div>
    <div>
      <p begin="90s" end="98s"><span tts:textAlign="start">Not a P node</span></p>
    </div>
  </body>
</tt>
)ttml";
    constexpr std::string_view kTextCombine = R"ttml(<tt xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata"
  xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
  xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
  xmlns="http://www.w3.org/ns/ttml"
  >
  <body>
    <div>
      <p begin="10s" end="18s">Text with <span tts:textCombine="all">combined</span> section.</p>
    </div>
    <div>
      <p begin="20s" end="28s">Text with <span tts:textCombine="none">un-combined</span> section.</p>
    </div>
    <div>
      <p begin="30s" end="38s">"No textCombine"</p>
    </div>
  </body>
</tt>
)ttml";
    constexpr std::string_view kTextEmphasis = R"ttml(<tt xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata"
  xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
  xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
  xmlns="http://www.w3.org/ns/ttml">
  <head>
    <region xml:id="region_tbrl" tts:extent="80.000% 80.000%" tts:origin="10.000% 10.000%" tts:writingMode="tbrl"/>
    <region xml:id="region_tblr" tts:extent="80.000% 80.000%" tts:origin="10.000% 10.000%" tts:writingMode="tblr"/>
    <region xml:id="region_tb" tts:extent="80.000% 80.000%" tts:origin="10.000% 10.000%" tts:writingMode="tb"/>
    <region xml:id="region_lr" tts:extent="80.000% 80.000%" tts:origin="10.000% 10.000%" tts:writingMode="lr"/>
  </head>
  <body>
    <div>
      <p begin="10s" end="18s">None <span tts:textEmphasis="none">おはよ</span></p>
    </div>
    <div>
      <p begin="20s" end="28s">Auto <span tts:textEmphasis="auto">ございます</span></p>
    </div>
    <div>
      <p begin="30s" end="38s">Filled circle <span tts:textEmphasis="filled circle">こんばんは</span></p>
    </div>
    <div>
      <p begin="40s" end="48s">Filled dot <span tts:textEmphasis="filled dot">ございます</span></p>
    </div>
    <div>
      <p begin="50s" end="58s">Filled sesame <span tts:textEmphasis="filled sesame">おはよ</span></p>
    </div>
    <div>
      <p begin="60s" end="68s">Open circle before <span tts:textEmphasis="open circle before">ございます</span></p>
    </div>
    <div>
      <p begin="70s" end="78s">Open dot after <span tts:textEmphasis="open dot after">おはよ</span></p>
    </div>
    <div>
      <p begin="80s" end="88s">Open sesame outside <span tts:textEmphasis="open sesame outside">ございます</span></p>
    </div>
    <div>
      <p begin="90s" end="98s">Auto outside <span tts:textEmphasis="auto outside">おはよ</span></p>
    </div>
    <div>
      <p begin="100s" end="108s">Circle before <span tts:textEmphasis="circle before">ございます</span></p>
    </div>
    <div>
      <p begin="110s" end="118s">Sesame after <span tts:textEmphasis="sesame after">おはよ</span></p>
    </div>
    <div>
      <p begin="120s" end="128s">Dot outside <span tts:textEmphasis="dot outside">ございます</span></p>
    </div>
    <div>
      <p begin="130s" end="138s">No textEmphasis property <span>おはよ</span></p>
    </div>
    <div>
      <p begin="140s" end="148s" region="region_tbrl">Auto (TBLR) <span tts:textEmphasis="auto">ございます</span></p>
    </div>
    <div>
      <p begin="150s" end="158s" region="region_tblr">Auto (TBRL) <span tts:textEmphasis="auto">おはよ</span></p>
    </div>
    <div>
      <p begin="160s" end="168s" region="region_tb">Auto (TB) <span tts:textEmphasis="auto">ございます</span></p>
    </div>
    <div>
      <p begin="170s" end="178s" region="region_lr">Auto (LR) <span tts:textEmphasis="auto">おはよ</span></p>
    </div>

  </body>
</tt>
)ttml";
    constexpr std::string_view kVerticalText = R"ttml(<tt xmlns:ttm="http://www.w3.org/2006/10/ttaf1#metadata"
    xmlns:ttp="http://www.w3.org/2006/10/ttaf1#parameter"
    xmlns:tts="http://www.w3.org/2006/10/ttaf1#style"
    xmlns="http://www.w3.org/ns/ttml"
    >
  <head>
    <layout>
      <region id="right-to-left" tts:extent="80% 80%" tts:origin="10% 10%" tts:writingMode="tbrl" />
      <region id="left-to-right" tts:extent="80% 80%" tts:origin="10% 10%" tts:writingMode="tblr" />
    </layout>
  </head>

  <body>
    <div>
      <p begin="10s" end="18s" region="right-to-left">Vertical right-to-left (e.g. Japanese)</p>
    </div>
    <div>
      <p begin="20s" end="28s" region="left-to-right">Vertical left-to-right (e.g. Mongolian)</p>
    </div>
    <div>
      <p begin="30s" end="38s">Horizontal text</p>
    </div>
  </body>
</tt>
)ttml";

    std::vector<CuesWithTiming> Parse(std::string_view file, SubtitleOutputOptions o = SubtitleOutputOptions::AllCues()) {
        TtmlParser parser;
        std::vector<CuesWithTiming> out;
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(file.data());
        parser.Parse(std::span(bytes, file.size()), o, [&](CuesWithTiming c) { out.push_back(std::move(c)); });
        return out;
    }
    const Cue& OnlyCue(const std::vector<CuesWithTiming>& all, std::size_t i) {
        static const Cue none;
        CHECK(i < all.size() && all[i].cues.size() == 1);
        return i < all.size() && all[i].cues.size() == 1 ? all[i].cues[0] : none;
    }
    const AnnotatedString& OnlyText(const std::vector<CuesWithTiming>& all, std::size_t i) { return OnlyCue(all, i).text; }
    std::vector<std::string> Texts(const CuesWithTiming& c) {
        std::vector<std::string> t;
        for (const auto& cue : c.cues) t.push_back(cue.text.Text());
        return t;
    }
    bool Timing(const CuesWithTiming& c, std::int64_t start, std::int64_t end) {
        return c.startTimeUs == start && c.endTimeUs == end && c.durationUs == end - start;
    }
    template<typename F> bool Has(const AnnotatedString& t, int start, int end, F&& match) {
        for (const auto& r : t.SpanStyles())
            if (r.start == start && r.end == end && match(r.item)) return true;
        return false;
    }
    template<typename F> bool HasNone(const AnnotatedString& t, F&& match) {
        for (const auto& r : t.SpanStyles())
            if (match(r.item)) return false;
        return true;
    }
    template<typename F> bool HasWhole(const AnnotatedString& t, F&& match) { return Has(t, 0, t.Length(), std::forward<F>(match)); }
    auto Bold = [](const SpanStyle& s) { return s.fontWeight == kiln::text::FontWeight::Bold() && !s.fontStyle; };
    auto Italic = [](const SpanStyle& s) { return s.fontStyle == kiln::text::FontStyle::Italic && !s.fontWeight; };
    auto BoldItalic = [](const SpanStyle& s) { return s.fontWeight == kiln::text::FontWeight::Bold() && s.fontStyle == kiln::text::FontStyle::Italic; };
    auto AnyStyle = [](const SpanStyle& s) { return s.fontWeight.has_value() || s.fontStyle.has_value(); };
    auto Underline = [](const SpanStyle& s) { return s.textDecoration == kiln::text::TextDecoration::Underline; };
    auto Strike = [](const SpanStyle& s) { return s.textDecoration == kiln::text::TextDecoration::LineThrough; };
    auto Fg = [](std::uint32_t c) { return [c](const SpanStyle& s) { return s.color == kiln::ui::Color(c); }; };
    auto AnyFg = [](const SpanStyle& s) { return s.color != kiln::ui::Color::Unspecified(); };
    auto Bg = [](std::uint32_t c) { return [c](const SpanStyle& s) { return s.background == kiln::ui::Color(c); }; };
    auto AnyBg = [](const SpanStyle& s) { return s.background != kiln::ui::Color::Unspecified(); };
    // TypefaceSpan(family): the generic families, else a device font by name.
    auto Family = [](std::string name) {
        return [name](const SpanStyle& s) {
            if (!s.fontFamily) return false;
            if (name == "serif") return *s.fontFamily == kiln::text::FontFamily::Serif();
            if (name == "sans-serif") return *s.fontFamily == kiln::text::FontFamily::SansSerif();
            if (name == "monospace") return *s.fontFamily == kiln::text::FontFamily::Monospace();
            if (name == "cursive") return *s.fontFamily == kiln::text::FontFamily::Cursive();
            return s.fontFamily->kind == kiln::text::FontFamily::Kind::Fonts && s.fontFamily->fonts.size() == 1 &&
                   s.fontFamily->fonts[0] == kiln::text::Font::Device(name);
        };
    };
    auto AbsoluteSize = [](float sp) { return [sp](const SpanStyle& s) { return s.fontSize == kiln::text::Sp(sp); }; };
    auto RelativeSize = [](float em) { return [em](const SpanStyle& s) { return s.fontSize.type == kiln::text::TextUnit::Type::Em && std::abs(s.fontSize.value - em) < 1e-6f; }; };
    auto AnySize = [](const SpanStyle& s) { return s.fontSize.type != kiln::text::TextUnit::Type::Unspecified; };
    std::uint32_t Ttml(std::string_view color) { return ttml::ParseTtmlColor(color); }
    bool HasAnnotation(const AnnotatedString& t, std::string_view tag, int start, int end, std::string_view value) {
        for (const auto& r : t.GetStringAnnotations(tag, 0, t.Length()))
            if (r.start == start && r.end == end && r.item == value) return true;
        return false;
    }
    bool HasNoAnnotation(const AnnotatedString& t, std::string_view tag) { return t.GetStringAnnotations(tag, 0, t.Length()).empty(); }
}

TEST(TtmlParserTimingAndOutputOptions) {
    {   // simple_allCues
        const auto all = Parse(kSimple);
        CHECK_EQ(all.size(), std::size_t(3));
        if (all.size() == 3) {
            CHECK(Timing(all[0], 10'000'000, 18'000'000) && Texts(all[0]) == std::vector<std::string>{ "cue 1" });
            CHECK(Timing(all[1], 20'000'000, 28'000'000) && Texts(all[1]) == std::vector<std::string>{ "cue 2" });
            CHECK(Timing(all[2], 30'000'000, 38'000'000) && Texts(all[2]) == std::vector<std::string>{ "cue 3" });
        }
    }
    {   // simple_onlyCuesAfterTime: the first truncated to the start time
        const auto cues = Parse(kSimple, SubtitleOutputOptions::OnlyCuesAfter(11'000'000));
        CHECK_EQ(cues.size(), std::size_t(3));
        if (cues.size() == 3) {
            CHECK(cues[0].startTimeUs == 11'000'000 && Texts(cues[0]) == std::vector<std::string>{ "cue 1" });
            CHECK(OnlyText(cues, 1).Text() == "cue 2" && OnlyText(cues, 2).Text() == "cue 3");
        }
    }
    {   // simple_cuesAfterTimeThenCuesBefore: the part before the start time last
        const auto cues = Parse(kSimple, SubtitleOutputOptions::CuesAfterThenRemainingCuesBefore(11'000'000));
        CHECK_EQ(cues.size(), std::size_t(4));
        if (cues.size() == 4) {
            CHECK(cues[0].startTimeUs == 11'000'000 && Texts(cues[0]) == std::vector<std::string>{ "cue 1" });
            CHECK(OnlyText(cues, 1).Text() == "cue 2" && OnlyText(cues, 2).Text() == "cue 3");
            CHECK(cues[3].startTimeUs == 10'000'000 && cues[3].endTimeUs == 11'000'000 && Texts(cues[3]) == std::vector<std::string>{ "cue 1" });
        }
    }
    {   // inheritBeginFromDiv_allCues: a p without begin in a timed div starts with it
        const auto all = Parse(kInheritBeginFromDiv);
        CHECK_EQ(all.size(), std::size_t(6));
        if (all.size() == 6) {
            CHECK(all[0].startTimeUs == 69'583'000 && all[0].endTimeUs == 71'125'000 && Texts(all[0]) == std::vector<std::string>{ "Lara." });
            CHECK(all[1].startTimeUs == 72'000'000 && all[1].endTimeUs == 74'500'000 && Texts(all[1]) == std::vector<std::string>{ "Stil." });
            CHECK(all[2].startTimeUs == 122'000'000 && all[2].endTimeUs == 125'000'000 && Texts(all[2]) == std::vector<std::string>{ "offset" });
            CHECK(all[3].startTimeUs == 180'000'000 && all[3].endTimeUs == 184'000'000 && Texts(all[3]) == std::vector<std::string>{ "dur" });
            CHECK(all[4].startTimeUs == 242'000'000 && all[4].endTimeUs == 245'000'000 && Texts(all[4]) == std::vector<std::string>{ "nested" });
            CHECK(all[5].startTimeUs == 300'000'000 && all[5].endTimeUs == 302'000'000 && Texts(all[5]) == std::vector<std::string>{ "bare" });
        }
    }
    const std::string c1 = "cue 1", c12 = "cue 1\ncue 2: nested inside cue 1", c123 = "cue 1\ncue 2: nested inside cue 1\ncue 3: overlaps with cue 2",
                      c13 = "cue 1\ncue 3: overlaps with cue 2", c3 = "cue 3: overlaps with cue 2";
    {   // overlappingTimes_allCues
        const auto all = Parse(kOverlappingTimes);
        CHECK_EQ(all.size(), std::size_t(5));
        if (all.size() == 5) {
            CHECK(Timing(all[0], 10'000'000, 15'000'000) && Texts(all[0]) == std::vector<std::string>{ c1 });
            CHECK(Timing(all[1], 15'000'000, 16'000'000) && Texts(all[1]) == std::vector<std::string>{ c12 });
            CHECK(Timing(all[2], 16'000'000, 20'000'000) && Texts(all[2]) == std::vector<std::string>{ c123 });
            CHECK(Timing(all[3], 20'000'000, 25'000'000) && Texts(all[3]) == std::vector<std::string>{ c13 });
            CHECK(Timing(all[4], 25'000'000, 28'000'000) && Texts(all[4]) == std::vector<std::string>{ c3 });
        }
    }
    {   // overlappingTimes_onlyCuesAfterTime
        const auto cues = Parse(kOverlappingTimes, SubtitleOutputOptions::OnlyCuesAfter(11'000'000));
        CHECK_EQ(cues.size(), std::size_t(5));
        if (cues.size() == 5) {
            CHECK(cues[0].startTimeUs == 11'000'000 && Texts(cues[0]) == std::vector<std::string>{ c1 });
            CHECK(OnlyText(cues, 1).Text() == c12 && OnlyText(cues, 2).Text() == c123 && OnlyText(cues, 3).Text() == c13 && OnlyText(cues, 4).Text() == c3);
        }
    }
    {   // overlappingTimes_cuesAfterTimeThenCuesBefore
        const auto cues = Parse(kOverlappingTimes, SubtitleOutputOptions::CuesAfterThenRemainingCuesBefore(11'000'000));
        CHECK_EQ(cues.size(), std::size_t(6));
        if (cues.size() == 6) {
            CHECK(cues[0].startTimeUs == 11'000'000 && Texts(cues[0]) == std::vector<std::string>{ c1 });
            CHECK(OnlyText(cues, 1).Text() == c12 && OnlyText(cues, 2).Text() == c123 && OnlyText(cues, 3).Text() == c13 && OnlyText(cues, 4).Text() == c3);
            CHECK(cues[5].startTimeUs == 10'000'000 && cues[5].endTimeUs == 11'000'000 && Texts(cues[5]) == std::vector<std::string>{ c1 });
        }
    }
}

TEST(TtmlParserInlineAttributes) {
    const auto all = Parse(kInlineStyleAttributes);
    CHECK_EQ(all.size(), std::size_t(2));
    if (all.size() != 2) return;
    {   // inlineAttributes
        const auto& t = OnlyText(all, 0);
        CHECK(t.Text() == "text 1" && HasWhole(t, Family("serif")) && HasWhole(t, BoldItalic) && HasWhole(t, Underline));
        CHECK(HasWhole(t, Bg(Ttml("blue"))) && HasWhole(t, Fg(Ttml("yellow"))));
    }
    {   // inheritInlineAttributes, lime (#FF00FF00, not #00FF00)
        const auto& t = OnlyText(all, 1);
        CHECK(t.Text() == "text 2" && HasWhole(t, Family("sansSerif")) && HasWhole(t, Italic) && HasWhole(t, Strike));
        CHECK(HasWhole(t, Bg(0xFF00FFFFu)) && HasWhole(t, Fg(Ttml("lime"))) && HasWhole(t, Fg(0xFF00FF00u)));
    }
}

TEST(TtmlParserInheritsStyles) {
    {   // inheritGlobalStyle
        const auto all = Parse(kInheritStyle);
        CHECK_EQ(all.size(), std::size_t(1));
        const auto& t = OnlyText(all, 0);
        CHECK(t.Text() == "text 1" && HasWhole(t, Family("serif")) && HasWhole(t, BoldItalic) && HasWhole(t, Underline));
        CHECK(HasWhole(t, Bg(0xFF0000FFu)) && HasWhole(t, Fg(0xFFFFFF00u)));
    }
    {   // inheritGlobalStyleOverriddenByInlineAttributes
        const auto all = Parse(kInheritAndOverrideStyle);
        CHECK_EQ(all.size(), std::size_t(3));
        const auto& a = OnlyText(all, 0);
        CHECK(a.Text() == "default + s0 styles" && HasWhole(a, Family("serif")) && HasWhole(a, BoldItalic) && HasWhole(a, Underline));
        CHECK(HasWhole(a, Bg(0xFF0000FFu)) && HasWhole(a, Fg(0xFFFFFF00u)) && HasWhole(a, RelativeSize(1.5f)));
        const auto& b = OnlyText(all, 1);
        CHECK(b.Text() == "default + s0 + overrides" && HasWhole(b, Family("sansSerif")) && HasWhole(b, Italic) && HasWhole(b, Underline));
        CHECK(HasWhole(b, Bg(0xFFFF0000u)) && HasWhole(b, Fg(0xFFFFFF00u)) && HasWhole(b, RelativeSize(0.9f)));
        const auto& c = OnlyText(all, 2);
        CHECK(c.Text() == "default styling only" && HasWhole(c, RelativeSize(0.75f)));
    }
    {   // inheritGlobalAndParent
        const auto all = Parse(kInheritGlobalAndParent);
        CHECK_EQ(all.size(), std::size_t(2));
        const auto& a = OnlyText(all, 0);
        CHECK(a.Text() == "text 1" && HasWhole(a, Family("sansSerif")) && HasWhole(a, Strike) && HasWhole(a, Bg(0xFFFF0000u)) && HasWhole(a, Fg(Ttml("lime"))));
        const auto& b = OnlyText(all, 1);
        CHECK(b.Text() == "text 2" && HasWhole(b, Family("serif")) && HasWhole(b, BoldItalic) && HasWhole(b, Underline) && HasWhole(b, Strike));
        CHECK(HasWhole(b, Bg(0xFF0000FFu)) && HasWhole(b, Fg(0xFFFFFF00u)));
    }
    const auto multiple = Parse(kInheritMultipleStyles);
    CHECK_EQ(multiple.size(), std::size_t(6));
    if (multiple.size() == 6) {
        {   // inheritMultipleStyles
            const auto& t = OnlyText(multiple, 0);
            CHECK(t.Text() == "text 1" && HasWhole(t, Family("sansSerif")) && HasWhole(t, BoldItalic) && HasWhole(t, Strike));
            CHECK(HasWhole(t, Bg(0xFF0000FFu)) && HasWhole(t, Fg(0xFFFFFF00u)));
        }
        {   // inheritMultipleStylesWithoutLocalAttributes
            const auto& t = OnlyText(multiple, 1);
            CHECK(t.Text() == "text 2" && HasWhole(t, Family("sansSerif")) && HasWhole(t, BoldItalic) && HasWhole(t, Strike));
            CHECK(HasWhole(t, Bg(0xFF0000FFu)) && HasWhole(t, Fg(0xFF000000u)));
        }
        {   // mergeMultipleStylesWithParentStyle
            const auto& t = OnlyText(multiple, 2);
            CHECK(t.Text() == "text 2.5" && HasWhole(t, Family("sansSerifInline")) && HasWhole(t, Italic) && HasWhole(t, Underline) && HasWhole(t, Strike));
            CHECK(HasWhole(t, Bg(0xFFFF0000u)) && HasWhole(t, Fg(0xFFFFFF00u)));
        }
        {   // emptyStyleAttribute, nonexistingStyleId
            const auto& e = OnlyText(multiple, 3);
            CHECK(multiple[3].startTimeUs == 40'000'000 && e.Text() == "text 3" && e.Annotations().empty());
            const auto& n = OnlyText(multiple, 4);
            CHECK(multiple[4].startTimeUs == 50'000'000 && n.Text() == "text 4" && n.Annotations().empty());
        }
        {   // nonExistingAndExistingStyleIdWithRedundantSpaces
            const auto& t = OnlyText(multiple, 5);
            CHECK(multiple[5].startTimeUs == 60'000'000 && t.Text() == "text 5" && HasWhole(t, Bg(0xFFFF0000u)));
        }
    }
    {   // multipleChaining: only the second's font colour differs
        const auto all = Parse(kChainMultipleStyles);
        CHECK_EQ(all.size(), std::size_t(2));
        for (std::size_t i = 0; i < 2 && i < all.size(); ++i) {
            const auto& t = OnlyText(all, i);
            CHECK(t.Text() == (i == 0 ? "text 1" : "text 2") && HasWhole(t, Family("serif")) && HasWhole(t, Bg(0xFFFF0000u)));
            CHECK(HasWhole(t, Fg(i == 0 ? 0xFF000000u : 0xFFFF0000u)) && HasWhole(t, BoldItalic) && HasWhole(t, Strike));
        }
    }
    {   // noUnderline, noLinethrough: inline attributes override the global ones
        const auto all = Parse(kNoUnderlineLinethrough);
        CHECK_EQ(all.size(), std::size_t(2));
        CHECK(OnlyText(all, 0).Text() == "text 1" && HasNone(OnlyText(all, 0), Underline));
        CHECK(OnlyText(all, 1).Text() == "text 2" && HasNone(OnlyText(all, 1), Strike));
    }
}

TEST(TtmlParserRegions) {
    // multipleRegions
    const auto all = Parse(kMultipleRegions);
    CHECK_EQ(all.size(), std::size_t(6));
    if (all.size() != 6) return;
    CHECK_EQ(all[0].cues.size(), std::size_t(2));
    if (all[0].cues.size() == 2) {
        const Cue &a = all[0].cues[0], &b = all[0].cues[1];
        CHECK(a.text.Text() == "lorem" && a.position == 10.0f / 100 && a.line == 10.0f / 100 && a.size == 20.0f / 100);
        CHECK(b.text.Text() == "amet" && b.position == 60.0f / 100 && b.line == 10.0f / 100 && b.size == 20.0f / 100);
    }
    const Cue& ipsum = OnlyCue(all, 1);
    CHECK(ipsum.text.Text() == "ipsum" && ipsum.position == 40.0f / 100 && ipsum.line == 40.0f / 100 && ipsum.size == 20.0f / 100);
    const Cue& dolor = OnlyCue(all, 2);
    CHECK(dolor.text.Text() == "dolor" && dolor.position == 10.0f / 100 && dolor.line == 80.0f / 100 && dolor.size == 1.0f);
    const Cue& first = OnlyCue(all, 3);
    CHECK(first.text.Text() == "They first said this" && first.position == 45.0f / 100 && first.line == 45.0f / 100 && first.size == 35.0f / 100);
    CHECK(OnlyCue(all, 4).text.Text() == "They first said this\nThen this");
    const Cue& last = OnlyCue(all, 5);
    CHECK(last.text.Text() == "They first said this\nThen this\nFinally this" && last.position == 45.0f / 100 && last.line == 45.0f / 100);
}

TEST(TtmlParserFontSizesAndFrameRates) {
    {   // fontSizeSpans
        const auto all = Parse(kFontSize);
        CHECK_EQ(all.size(), std::size_t(5));
        if (all.size() == 5) {
            CHECK(OnlyText(all, 0).Text() == "text 1" && HasWhole(OnlyText(all, 0), AbsoluteSize(32)));
            CHECK(OnlyText(all, 1).Text() == "text 2" && HasWhole(OnlyText(all, 1), RelativeSize(2.2f)));
            CHECK(OnlyText(all, 2).Text() == "text 3" && HasWhole(OnlyText(all, 2), RelativeSize(1.5f)));
            CHECK(OnlyText(all, 3).Text() == "two values" && HasWhole(OnlyText(all, 3), AbsoluteSize(16)));
            CHECK(OnlyText(all, 4).Text() == "leading dot" && HasWhole(OnlyText(all, 4), RelativeSize(0.5f)));
        }
    }
    {   // fontSizeWithMissingUnitIsIgnored, fontSizeWithInvalidValueIsIgnored, fontSizeWithEmptyValueIsIgnored
        const auto noUnit = Parse(kFontSizeNoUnit), invalid = Parse(kFontSizeInvalid), empty = Parse(kFontSizeEmpty);
        CHECK(noUnit.size() == 1 && invalid.size() == 3 && empty.size() == 1);
        if (noUnit.size() == 1) CHECK(OnlyText(noUnit, 0).Text() == "no unit" && HasNone(OnlyText(noUnit, 0), AnySize));
        if (invalid.size() == 3) {
            CHECK(OnlyText(invalid, 0).Text() == "invalid" && HasNone(OnlyText(invalid, 0), AnySize));
            CHECK(OnlyText(invalid, 1).Text() == "invalid" && HasNone(OnlyText(invalid, 1), AnySize));
            CHECK(OnlyText(invalid, 2).Text() == "invalid dot" && HasNone(OnlyText(invalid, 2), AnySize));
        }
        if (empty.size() == 1) CHECK(OnlyText(empty, 0).Text() == "empty" && HasNone(OnlyText(empty, 0), AnySize));
    }
    {   // frameRate
        const auto all = Parse(kFrameRate);
        CHECK_EQ(all.size(), std::size_t(2));
        if (all.size() == 2) {
            CHECK(Timing(all[0], 1'000'000, 1'010'000));
            CHECK(std::abs(double(all[1].startTimeUs) - 1'001'000'000) <= 1000);
            CHECK(std::abs(double(all[1].durationUs) - 1'001'000'000) <= 2000 && std::abs(double(all[1].endTimeUs) - 2'002'000'000) <= 2000);
        }
    }
}

TEST(TtmlParserImageCues) {
    // The host has no platform decoder: the PNG's size from its IHDR, blank pixels.
    struct PngHeaderDecoder {
        PngHeaderDecoder() {
            kiln::gfx::SetImageDecoder([](std::span<const std::uint8_t> b) -> std::optional<kiln::gfx::DecodedImage> {
                if (b.size() < 24 || b[1] != 'P' || b[2] != 'N' || b[3] != 'G') return std::nullopt;
                auto be = [&](std::size_t at) { return int((b[at] << 24) | (b[at + 1] << 16) | (b[at + 2] << 8) | b[at + 3]); };
                kiln::gfx::DecodedImage img;
                img.width = be(16);
                img.height = be(20);
                img.rgba.assign(std::size_t(img.width) * std::size_t(img.height) * 4, 0);
                return img;
            });
        }
        ~PngHeaderDecoder() { kiln::gfx::SetImageDecoder({}); }
    } decoder;
    auto image = [](const CuesWithTiming& c, float position, float line, float size, float height) {
        if (c.cues.size() != 1) return false;
        const Cue& cue = c.cues[0];
        return cue.text.Empty() && bool(cue.bitmap) && cue.position == position && cue.line == line && cue.size == size && cue.bitmapHeight == height;
    };
    {   // bitmapPercentageRegion
        const auto all = Parse(kBitmapPercentageRegion);
        CHECK_EQ(all.size(), std::size_t(3));
        if (all.size() == 3) {
            CHECK(Timing(all[0], 200'000, 3'000'000) && image(all[0], -24.2f / 100, 28.5f / 100, 51.0f / 100, 12.0f / 100));
            CHECK(Timing(all[1], 3'200'000, 6'937'000) && image(all[1], 21.0f / 100, 35.0f / 100, 57.0f / 100, 6.0f / 100));
            CHECK(all[2].startTimeUs == 7'200'000 && image(all[2], -24.2f / 100, 28.5f / 100, 51.0f / 100, 12.0f / 100));
        }
    }
    {   // bitmapPixelRegion
        const auto all = Parse(kBitmapPixelRegion);
        CHECK_EQ(all.size(), std::size_t(2));
        if (all.size() == 2) {
            CHECK(all[0].startTimeUs == 200'000 && all[0].durationUs == 2'800'000 && image(all[0], -307.0f / 1280, 562.0f / 720, 653.0f / 1280, 86.0f / 720));
            CHECK(all[1].startTimeUs == 3'200'000 && all[1].durationUs == 3'737'000 && image(all[1], 269.0f / 1280, 612.0f / 720, 730.0f / 1280, 43.0f / 720));
        }
    }
    {   // bitmapUnsupportedRegion
        const auto all = Parse(kBitmapUnsupportedRegion);
        CHECK_EQ(all.size(), std::size_t(2));
        const float unset = Cue::kDimenUnset;
        if (all.size() == 2) {
            CHECK(all[0].startTimeUs == 200'000 && all[0].durationUs == 2'800'000 && image(all[0], unset, unset, unset, unset));
            CHECK(all[1].startTimeUs == 3'200'000 && all[1].durationUs == 3'737'000 && image(all[1], unset, unset, unset, unset));
        }
    }
}

TEST(TtmlParserAlignmentAndLayoutFeatures) {
    using A = Cue::Alignment;
    {   // textAlign
        const auto all = Parse(kTextAlign);
        CHECK_EQ(all.size(), std::size_t(9));
        if (all.size() == 9) {
            const std::pair<const char*, std::optional<A>> expected[] = {
                { "Start alignment", A::Normal }, { "Left alignment", A::Normal }, { "Center alignment", A::Center },
                { "Right alignment", A::Opposite }, { "End alignment", A::Opposite }, { "Justify alignment (unsupported)", std::nullopt },
                { "No textAlign property", std::nullopt }, { "Ancestor start alignment", A::Normal }, { "Not a P node", std::nullopt } };
            for (std::size_t i = 0; i < 9; ++i) CHECK(OnlyCue(all, i).text.Text() == expected[i].first && OnlyCue(all, i).textAlignment == expected[i].second);
        }
    }
    {   // multiRowAlign
        const auto all = Parse(kMultiRowAlign);
        CHECK(all.size() >= 7);
        if (all.size() >= 7) {
            const std::optional<A> expected[] = { A::Normal, A::Center, A::Opposite, A::Normal, A::Opposite, std::nullopt, std::nullopt };
            for (std::size_t i = 0; i < 7; ++i) CHECK(OnlyCue(all, i).multiRowAlignment == expected[i]);
        }
    }
    {   // verticalText
        const auto all = Parse(kVerticalText);
        CHECK(all.size() >= 3);
        if (all.size() >= 3)
            CHECK(OnlyCue(all, 0).verticalType == Cue::kVerticalTypeRl && OnlyCue(all, 1).verticalType == Cue::kVerticalTypeLr && OnlyCue(all, 2).verticalType == Cue::kTypeUnset);
    }
    {   // textCombine
        const auto all = Parse(kTextCombine);
        CHECK(all.size() >= 3);
        if (all.size() >= 3) {
            CHECK(HasAnnotation(OnlyText(all, 0), kTextCombineUprightAnnotation, 10, 18, ""));
            CHECK(HasNoAnnotation(OnlyText(all, 1), kTextCombineUprightAnnotation) && HasNoAnnotation(OnlyText(all, 2), kTextCombineUprightAnnotation));
        }
    }
    {   // rubies: an unknown position draws over the text, as before it
        const auto all = Parse(kRubies);
        CHECK(all.size() >= 8);
        auto ruby = [](const AnnotatedString& t, int start, int end, const char* text, const char* position) {
            return HasAnnotation(t, kRubyAnnotation, start, end, text) && HasAnnotation(t, kRubyPositionAnnotation, start, end, position);
        };
        if (all.size() >= 8) {
            const std::string annotated = "Cue with annotated text.";
            CHECK(OnlyText(all, 0).Text() == annotated && ruby(OnlyText(all, 0), 9, 18, "1st rubies", "over") && ruby(OnlyText(all, 0), 19, 23, "2nd rubies", "over"));
            CHECK(OnlyText(all, 1).Text() == annotated && ruby(OnlyText(all, 1), 9, 18, "rubies", "over"));
            CHECK(OnlyText(all, 2).Text() == annotated && ruby(OnlyText(all, 2), 9, 18, "rubies", "over"));
            CHECK(OnlyText(all, 3).Text() == annotated && HasNoAnnotation(OnlyText(all, 3), kRubyAnnotation));
            CHECK(OnlyText(all, 4).Text() == "Cue with text." && HasNoAnnotation(OnlyText(all, 4), kRubyAnnotation));
            CHECK(OnlyText(all, 5).Text() == annotated && HasNoAnnotation(OnlyText(all, 5), kRubyAnnotation));
            CHECK(OnlyText(all, 6).Text() == annotated && ruby(OnlyText(all, 6), 9, 18, "rubies", "over"));
            CHECK(OnlyText(all, 7).Text() == annotated && ruby(OnlyText(all, 7), 9, 18, "rubies", "under"));
        }
    }
}

TEST(TtmlParserTextEmphasisShearAndStyledRegions) {
    {   // textEmphasis
        const auto all = Parse(kTextEmphasis);
        struct Row { const char* prefix; const char* word; const char* value; };
        const Row rows[] = {
            { "None ", "おはよ", "none unknown before" }, { "Auto ", "ございます", "circle filled before" },
            { "Filled circle ", "こんばんは", "circle filled before" }, { "Filled dot ", "ございます", "dot filled before" },
            { "Filled sesame ", "おはよ", "sesame filled before" }, { "Open circle before ", "ございます", "circle open before" },
            { "Open dot after ", "おはよ", "dot open after" }, { "Open sesame outside ", "ございます", "sesame open before" },
            { "Auto outside ", "おはよ", "circle filled before" }, { "Circle before ", "ございます", "circle filled before" },
            { "Sesame after ", "おはよ", "sesame filled after" }, { "Dot outside ", "ございます", "dot filled before" },
            { "No textEmphasis property ", "おはよ", nullptr }, { "Auto (TBLR) ", "ございます", "sesame filled before" },
            { "Auto (TBRL) ", "おはよ", "sesame filled before" }, { "Auto (TB) ", "ございます", "sesame filled before" },
            { "Auto (LR) ", "おはよ", "circle filled before" } };
        CHECK(all.size() >= 17);
        for (std::size_t i = 0; i < 17 && i < all.size(); ++i) {
            const auto& t = OnlyText(all, i);
            const int start = kiln::text::Utf16Length(rows[i].prefix), end = start + kiln::text::Utf16Length(rows[i].word);
            if (rows[i].value) CHECK(HasAnnotation(t, kTextEmphasisAnnotation, start, end, rows[i].value));
            else CHECK(HasNoAnnotation(t, kTextEmphasisAnnotation));
        }
    }
    {   // shear
        const auto all = Parse(kShear);
        const float expected[] = { 0, -15, 15, -15, -22.5f, 0, -90, 90 };
        CHECK(all.size() >= 8);
        for (std::size_t i = 0; i < 8 && i < all.size(); ++i) CHECK(std::abs(OnlyCue(all, i).shearDegrees - expected[i]) <= 0.01f);
    }
    {   // regionAttrsFromStyle
        const auto all = Parse(kInheritRegionAttributesFromStyle);
        CHECK(all.size() >= 3);
        if (all.size() >= 3) {
            CHECK(OnlyCue(all, 0).position == 10.0f / 100 && OnlyCue(all, 0).line == 10.0f / 100 && OnlyCue(all, 0).size == 20.0f / 100);
            CHECK(OnlyCue(all, 1).position == 30.0f / 100 && OnlyCue(all, 1).line == 30.0f / 100 && OnlyCue(all, 1).size == 40.0f / 100);
            CHECK(OnlyCue(all, 2).position == 30.0f / 100 && OnlyCue(all, 2).line == 30.0f / 100 && OnlyCue(all, 2).size == 20.0f / 100);
        }
    }
    {   // regionDisplayAlignFromStyle
        const auto all = Parse(kFallbackDisplayAlignFromStyle);
        const int expected[] = { Cue::kAnchorTypeStart, Cue::kAnchorTypeStart, Cue::kAnchorTypeMiddle, Cue::kAnchorTypeEnd, Cue::kAnchorTypeEnd };
        CHECK(all.size() >= 5);
        for (std::size_t i = 0; i < 5 && i < all.size(); ++i) CHECK(OnlyCue(all, i).lineAnchor == expected[i]);
    }
    CHECK(TtmlParser().GetCueReplacementBehavior() == CueReplacementBehavior::Merge);
}

// media3's TtmlStyleTest.
TEST(TtmlStyleInheritsChainsAndHoldsItsValues) {
    using ttml::TextEmphasis;
    using ttml::TtmlStyle;
    auto populated = [] {
        TtmlStyle s;
        s.SetId("id").SetItalic(true).SetBold(true).SetBackgroundColor(0xFF000000u).SetFontColor(0xFFFFFFFFu).SetLinethrough(true).SetUnderline(true);
        s.SetFontFamily("serif").SetFontSize(12.5f).SetFontSizeUnit(TtmlStyle::kFontSizeUnitEm).SetRubyType(TtmlStyle::kRubyTypeText);
        s.SetRubyPosition(kTextAnnotationPositionAfter).SetTextAlign(Cue::Alignment::Center).SetMultiRowAlign(Cue::Alignment::Normal).SetTextCombine(true);
        s.SetTextEmphasis(TextEmphasis::Parse("dot before")).SetShearPercentage(16);
        return s;
    }();
    for (const bool chain : { false, true }) {   // inheritStyle, chainStyle
        TtmlStyle s;
        if (chain) s.Chain(&populated);
        else s.Inherit(&populated);
        CHECK(!s.GetId() && s.IsUnderline() && s.IsLinethrough() && s.GetStyle() == TtmlStyle::kStyleBoldItalic && s.GetFontFamily() == "serif");
        CHECK(s.GetFontColor() == 0xFFFFFFFFu && s.GetFontSize() == 12.5f && s.GetFontSizeUnit() == TtmlStyle::kFontSizeUnitEm);
        CHECK(s.GetRubyPosition() == kTextAnnotationPositionAfter && s.GetTextAlign() == Cue::Alignment::Center && s.GetMultiRowAlign() == Cue::Alignment::Normal);
        CHECK(s.GetTextCombine() && s.GetShearPercentage() == 16);
        CHECK(s.GetTextEmphasis() && s.GetTextEmphasis()->markShape == TextEmphasis::kMarkShapeDot &&
              s.GetTextEmphasis()->markFill == TextEmphasis::kMarkFillFilled && s.GetTextEmphasis()->position == kTextAnnotationPositionBefore);
        // Only chaining takes the background and the ruby type.
        if (chain) CHECK(s.GetBackgroundColor() == 0xFF000000u && s.GetRubyType() == TtmlStyle::kRubyTypeText);
        else CHECK(!s.HasBackgroundColor() && s.GetRubyType() == TtmlStyle::kUnspecified);
    }
    TtmlStyle s;   // style
    CHECK(s.GetStyle() == TtmlStyle::kUnspecified);
    s.SetItalic(true);
    CHECK(s.GetStyle() == TtmlStyle::kStyleItalic);
    s.SetBold(true);
    CHECK(s.GetStyle() == TtmlStyle::kStyleBoldItalic);
    s.SetItalic(false);
    CHECK(s.GetStyle() == TtmlStyle::kStyleBold);
    s.SetBold(false);
    CHECK(s.GetStyle() == TtmlStyle::kStyleNormal);
    TtmlStyle d;   // linethrough, underline, fontFamily, fontColor, fontSize, fontSizeUnit, backgroundColor, id
    CHECK(!d.IsLinethrough() && !d.IsUnderline() && !d.GetFontFamily() && !d.HasFontColor() && d.GetFontSize() == 0);
    CHECK(d.GetFontSizeUnit() == TtmlStyle::kUnspecified && !d.HasBackgroundColor() && !d.GetId());
    CHECK_THROWS(d.GetFontColor());
    d.SetLinethrough(true).SetUnderline(true).SetFontFamily("serif").SetFontColor(0xFF000000u).SetFontSize(10.5f).SetFontSizeUnit(TtmlStyle::kFontSizeUnitEm);
    d.SetBackgroundColor(0xFF000000u).SetId("id");
    CHECK(d.IsLinethrough() && d.IsUnderline() && d.GetFontFamily() == "serif" && d.GetFontColor() == 0xFF000000u && d.GetFontSize() == 10.5f);
    CHECK(d.GetFontSizeUnit() == TtmlStyle::kFontSizeUnitEm && d.GetBackgroundColor() == 0xFF000000u && d.GetId() == "id");
    d.SetLinethrough(false).SetUnderline(false).SetFontFamily(std::nullopt).SetId(std::nullopt);
    CHECK(!d.IsLinethrough() && !d.IsUnderline() && !d.GetFontFamily() && !d.GetId());
    TtmlStyle r;   // rubyType, rubyPosition, textAlign, multiRowAlign, textCombine, textEmphasis, shear
    CHECK(r.GetRubyType() == TtmlStyle::kUnspecified && r.GetRubyPosition() == kTextAnnotationPositionUnknown && !r.GetTextAlign() && !r.GetMultiRowAlign());
    CHECK(!r.GetTextCombine() && !r.GetTextEmphasis() && r.GetShearPercentage() == TtmlStyle::kUnspecifiedShear);
    r.SetRubyType(TtmlStyle::kRubyTypeBase).SetRubyPosition(kTextAnnotationPositionBefore).SetTextAlign(Cue::Alignment::Opposite);
    CHECK(r.GetRubyType() == TtmlStyle::kRubyTypeBase && r.GetRubyPosition() == kTextAnnotationPositionBefore && r.GetTextAlign() == Cue::Alignment::Opposite);
    r.SetTextAlign(std::nullopt);
    CHECK(!r.GetTextAlign());
    for (auto a : { Cue::Alignment::Center, Cue::Alignment::Normal, Cue::Alignment::Opposite }) CHECK(r.SetMultiRowAlign(a).GetMultiRowAlign() == a);
    CHECK(r.SetTextCombine(true).GetTextCombine());
    r.SetTextEmphasis(TextEmphasis::Parse("open sesame after"));
    CHECK(r.GetTextEmphasis()->markShape == TextEmphasis::kMarkShapeSesame && r.GetTextEmphasis()->markFill == TextEmphasis::kMarkFillOpen &&
          r.GetTextEmphasis()->position == kTextAnnotationPositionAfter);
    for (float shear : { 101.0f, -200.0f, 0.1f }) CHECK(r.SetShearPercentage(shear).GetShearPercentage() == shear);
}

// media3's TtmlRenderUtilTest: resolveStyle, which chains into the inline style in place.
TEST(TtmlRenderUtilResolvesStyles) {
    using ttml::TtmlStyle;
    auto globals = [] {
        ttml::StyleMap m;
        auto s0 = std::make_shared<TtmlStyle>();
        s0->SetId("s0").SetBackgroundColor(0xFF000000u).SetBold(true);
        auto s1 = std::make_shared<TtmlStyle>();
        s1->SetId("s1").SetBackgroundColor(0xFFFF0000u).SetFontColor(0xFFFF0000u).SetItalic(true);
        m["s0"] = s0;
        m["s1"] = s1;
        return m;
    };
    CHECK(!ttml::ResolveStyle(nullptr, std::nullopt, {}));   // resolveStyleNoStyleAtAll
    {   // resolveStyleSingleReferentialStyle: that very style
        const auto g = globals();
        CHECK(ttml::ResolveStyle(nullptr, std::vector<std::string>{ "s0" }, g) == g.at("s0"));
    }
    {   // resolveStyleMultipleReferentialStyles: a new chained style
        const auto g = globals();
        const auto r = ttml::ResolveStyle(nullptr, std::vector<std::string>{ "s0", "s1" }, g);
        CHECK(r && r != g.at("s0") && r != g.at("s1") && !r->GetId());
        CHECK(r->GetBackgroundColor() == 0xFF000000u && r->GetFontColor() == 0xFFFF0000u && r->GetStyle() == TtmlStyle::kStyleBoldItalic);
    }
    for (const auto& ids : { std::vector<std::string>{ "s0" }, std::vector<std::string>{ "s0", "s1" } }) {
        // resolveMergeSingle / MultipleReferentialStyle(s)IntoInlineStyle: the inline style, kept where set
        const auto g = globals();
        auto inline_ = std::make_shared<TtmlStyle>();
        inline_->SetBackgroundColor(0xFFFFFF00u);
        const auto r = ttml::ResolveStyle(inline_, ids, g);
        CHECK(r == inline_ && r->GetBackgroundColor() == 0xFFFFFF00u);
        CHECK(r->GetStyle() == (ids.size() == 1 ? TtmlStyle::kStyleBold : TtmlStyle::kStyleBoldItalic));
    }
    auto only = std::make_shared<TtmlStyle>();   // resolveStyleOnlyInlineStyle
    CHECK(ttml::ResolveStyle(only, std::nullopt, {}) == only);
}

// media3's TextEmphasisTest.
TEST(TtmlTextEmphasisParses) {
    using E = ttml::TextEmphasis;
    CHECK(!E::Parse(std::nullopt));
    CHECK(!E::Parse(std::string_view("")));
    CHECK(!E::Parse(std::string_view("   ")));
    struct Row { const char* name; const char* value; std::optional<int> shape, fill, position; };
    const Row rows[] = {
        { "testNone", "none", E::kMarkShapeNone, std::nullopt, E::kPositionOutside },
        { "testAuto", "auto", E::kMarkShapeAuto, E::kMarkFillUnknown, E::kPositionOutside },
        { "testInvalid", "invalid", E::kMarkShapeAuto, E::kMarkFillUnknown, E::kPositionOutside },
        { "testAutoOutside", "auto outside", E::kMarkShapeAuto, E::kMarkFillUnknown, E::kPositionOutside },
        { "testAutoAfter", "auto after", E::kMarkShapeAuto, E::kMarkFillUnknown, kTextAnnotationPositionAfter },
        { "testFilled", "filled", E::kMarkShapeCircle, E::kMarkFillFilled, E::kPositionOutside },
        { "testOpen", "open", E::kMarkShapeCircle, E::kMarkFillOpen, E::kPositionOutside },
        { "testOpenAfter", "open after", E::kMarkShapeCircle, E::kMarkFillOpen, kTextAnnotationPositionAfter },
        { "testDotBefore", "dot before", E::kMarkShapeDot, E::kMarkFillFilled, kTextAnnotationPositionBefore },
        { "testCircleBefore", "circle before", E::kMarkShapeCircle, E::kMarkFillFilled, kTextAnnotationPositionBefore },
        { "testSesameBefore", "sesame before", E::kMarkShapeSesame, E::kMarkFillFilled, kTextAnnotationPositionBefore },
        { "testDotAfter", "dot after", E::kMarkShapeDot, E::kMarkFillFilled, kTextAnnotationPositionAfter },
        { "testCircleAfter", "circle after", E::kMarkShapeCircle, E::kMarkFillFilled, kTextAnnotationPositionAfter },
        { "testSesameAfter", "sesame  after", E::kMarkShapeSesame, E::kMarkFillFilled, kTextAnnotationPositionAfter },
        { "testDotOutside", "dot outside", E::kMarkShapeDot, E::kMarkFillFilled, E::kPositionOutside },
        { "testCircleOutside", "circle outside", E::kMarkShapeCircle, E::kMarkFillFilled, E::kPositionOutside },
        { "testSesameOutside", "sesame  outside", E::kMarkShapeSesame, E::kMarkFillFilled, E::kPositionOutside },
        { "testOpenDotAfter", "open dot after", E::kMarkShapeDot, E::kMarkFillOpen, kTextAnnotationPositionAfter },
        { "testOpenCircleAfter", "open circle after", E::kMarkShapeCircle, E::kMarkFillOpen, kTextAnnotationPositionAfter },
        { "testOpenSesameAfter", "open sesame  after", E::kMarkShapeSesame, E::kMarkFillOpen, kTextAnnotationPositionAfter },
        { "testOpenDotBefore", "open dot before", E::kMarkShapeDot, E::kMarkFillOpen, kTextAnnotationPositionBefore },
        { "testOpenCircleBefore", "open circle before", E::kMarkShapeCircle, E::kMarkFillOpen, kTextAnnotationPositionBefore },
        { "testOpenSesameBefore", "open sesame before", E::kMarkShapeSesame, E::kMarkFillOpen, kTextAnnotationPositionBefore },
        { "testOpenDotOutside", "open dot Outside", E::kMarkShapeDot, E::kMarkFillOpen, E::kPositionOutside },
        { "testOpenCircleOutside", "open circle outside", E::kMarkShapeCircle, E::kMarkFillOpen, E::kPositionOutside },
        { "testOpenSesameOutside", "open sesame outside", E::kMarkShapeSesame, E::kMarkFillOpen, E::kPositionOutside },
        { "testFilledDotOutside", "filled dot outside", E::kMarkShapeDot, E::kMarkFillFilled, E::kPositionOutside },
        { "testFilledCircleOutside", "filled circle outside", E::kMarkShapeCircle, E::kMarkFillFilled, E::kPositionOutside },
        { "testFilledSesameOutside", "filled sesame  outside", E::kMarkShapeSesame, E::kMarkFillFilled, E::kPositionOutside },
        { "testFilledDotAfter", "filled dot after", E::kMarkShapeDot, E::kMarkFillFilled, kTextAnnotationPositionAfter },
        { "testFilledCircleAfter", "filled circle after", E::kMarkShapeCircle, E::kMarkFillFilled, kTextAnnotationPositionAfter },
        { "testFilledSesameAfter", "filled sesame  after", E::kMarkShapeSesame, E::kMarkFillFilled, kTextAnnotationPositionAfter },
        { "testFilledDotBefore", "filled dot before", E::kMarkShapeDot, E::kMarkFillFilled, kTextAnnotationPositionBefore },
        { "testFilledCircleBefore", "filled circle before", E::kMarkShapeCircle, E::kMarkFillFilled, kTextAnnotationPositionBefore },
        { "testFilledSesameBefore", "filled sesame  before", E::kMarkShapeSesame, E::kMarkFillFilled, kTextAnnotationPositionBefore },
        { "testBeforeFilledSesame", "before filled sesame", E::kMarkShapeSesame, E::kMarkFillFilled, kTextAnnotationPositionBefore },
        { "testBeforeSesameFilled", "before sesame filled", E::kMarkShapeSesame, E::kMarkFillFilled, kTextAnnotationPositionBefore },
        { "testInvalidMarkShape", "before sesamee filled", E::kMarkShapeCircle, E::kMarkFillFilled, kTextAnnotationPositionBefore },
        { "testInvalidMarkFill", "before sesame filed", E::kMarkShapeSesame, E::kMarkFillFilled, kTextAnnotationPositionBefore },
        { "testInvalidPosition", "befour sesame filled", E::kMarkShapeSesame, E::kMarkFillFilled, E::kPositionOutside },
        { "testValidMixedWithInvalidDescription", "blue open sesame foo bar after", E::kMarkShapeSesame, E::kMarkFillOpen, kTextAnnotationPositionAfter },
        { "testColorDescriptionNotSupported", "blue", E::kMarkShapeAuto, E::kMarkFillUnknown, E::kPositionOutside },
        { "testQuotedStringStyleNotSupported", "\"x\" after", E::kMarkShapeAuto, E::kMarkFillUnknown, kTextAnnotationPositionAfter },
    };
    for (const Row& r : rows) {
        const auto e = E::Parse(std::string_view(r.value));
        CHECK(e.has_value());
        if (!e) continue;
        if (r.shape && e->markShape != *r.shape) { std::fprintf(stderr, "%s: shape %d\n", r.name, e->markShape); CHECK(false); }
        if (r.fill && e->markFill != *r.fill) { std::fprintf(stderr, "%s: fill %d\n", r.name, e->markFill); CHECK(false); }
        if (r.position && e->position != *r.position) { std::fprintf(stderr, "%s: position %d\n", r.name, e->position); CHECK(false); }
    }
}
