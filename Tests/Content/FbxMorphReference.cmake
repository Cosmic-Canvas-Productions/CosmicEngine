# CPU-only reference path. No DCC installation, network or graphics stack.
string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef suffix)
set(scratch "${CMAKE_CURRENT_BINARY_DIR}/FbxMorph-${suffix}")
if(EXISTS "${scratch}")
    message(FATAL_ERROR "FBX scratch already exists")
endif()
file(MAKE_DIRECTORY "${scratch}")
function(run)
    execute_process(COMMAND ${ARGV} RESULT_VARIABLE status)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "FBX comparison failed. Inputs retained in ${scratch}")
    endif()
endfunction()
if(visibilityOnly OR lightsOnly OR materialsOnly)
    if(materialsOnly)
        set(source "${CMAKE_CURRENT_LIST_DIR}/FbxMaterialRig.fbx")
        set(option "${scratch}/Repacked")
        # Keep the original non-uniform, off-axis texture placement. A
        # static swap, simultaneous keys, and an isolated swap channel
        # must all survive without changing which input owns each axis.
        file(READ "${source}" original)
        string(REPLACE "P: \"UVSet\"" "P: \"UVSwap\",\"bool\",\"\",\"A\",1\n            P: \"UVSet\"" Swap "${original}")
        set(curve [=[    AnimationCurveNode: 301, "AnimCurveNode::UVSwap","" {
        Properties70: {
            P: "d|UVSwap","Number","","A",1
        }
    }
    AnimationCurve: 302, "AnimCurve::", "" {
        Default: 1
        KeyVer: 4008
        KeyTime: *4 { a: -23093079000,0,23093079000,46186158000 }
        KeyValueFloat: *4 { a: 1,0,1,0 }
        KeyAttrFlags: *1 { a: 2 }
        KeyAttrDataFloat: *4 { a: 0,0,0,0 }
        KeyAttrRefCount: *1 { a: 4 }
    }
]=])
        set(connection [=[    C: "OO",301,101
    C: "OP",301,4,"UVSwap"
    C: "OP",302,301,"d|UVSwap"
]=])
        set(first [=[    C: "OO",200,101]=])
        string(REPLACE "    AnimationCurveNode: 200" "${curve}    AnimationCurveNode: 200" keyed "${Swap}")
        string(REPLACE "${first}" "${connection}${first}" SwapMotion "${keyed}")
        string(FIND "${SwapMotion}" "${first}" end)
        if(end LESS 0 OR Swap STREQUAL original OR SwapMotion STREQUAL Swap)
            message(FATAL_ERROR "Failed to construct FBX texture animation fixtures")
        endif()
        string(SUBSTRING "${SwapMotion}" 0 ${end} SwapOnly)
        string(APPEND SwapOnly "}\n")
        # A physical surface with a static swapped texture and independent
        # dynamic inputs, including signed anisotropy and HDR emission.
        file(READ "${CMAKE_CURRENT_LIST_DIR}/FbxPbrSurface.fbx" Physical)
        string(REGEX REPLACE "[^\n]*3dsMax\\|Parameters\\|emission_weight[^\n]*\n" "" LuminanceOnly "${Physical}")
        if(LuminanceOnly STREQUAL Physical)
            message(FATAL_ERROR "Failed to isolate the FBX luminance control")
        endif()
        # A Standard Surface uses one table to associate arbitrary
        # material names with shader inputs. Its second roughness
        # binding overrides the old, static numeric value.
        set(shader [=[    Implementation: 60, "Implementation::Standard","" {
        Properties70: {
            P: "RenderAPI","KString","","","ARNOLD_SHADER_ID"
        }
    }
    BindingTable: 61, "BindingTable::Surface","" {
        Entry: "Input|base_color","FbxPropertyEntry","baseColor","FbxSemanticEntry"
        Entry: "Input|base_weight","FbxPropertyEntry","base","FbxSemanticEntry"
        Entry: "LegacyGloss","FbxPropertyEntry","specularRoughness","FbxSemanticEntry"
        Entry: "Input|specular_roughness","FbxPropertyEntry","specularRoughness","FbxSemanticEntry"
        Entry: "Input|base_metalness","FbxPropertyEntry","metalness","FbxSemanticEntry"
        Entry: "Input|specular_color","FbxPropertyEntry","specularColor","FbxSemanticEntry"
        Entry: "Input|specular_weight","FbxPropertyEntry","specular","FbxSemanticEntry"
        Entry: "Input|specular_ior","FbxPropertyEntry","specularIOR","FbxSemanticEntry"
        Entry: "Input|transmission_weight","FbxPropertyEntry","transmission","FbxSemanticEntry"
        Entry: "Input|coat_weight","FbxPropertyEntry","coat","FbxSemanticEntry"
        Entry: "Input|coat_roughness","FbxPropertyEntry","coatRoughness","FbxSemanticEntry"
        Entry: "Input|fuzz_color","FbxPropertyEntry","sheenColor","FbxSemanticEntry"
        Entry: "Input|fuzz_weight","FbxPropertyEntry","sheen","FbxSemanticEntry"
        Entry: "Input|fuzz_roughness","FbxPropertyEntry","sheenRoughness","FbxSemanticEntry"
        Entry: "Input|emission_color","FbxPropertyEntry","emissionColor","FbxSemanticEntry"
        Entry: "Input|emission_weight","FbxPropertyEntry","emission","FbxSemanticEntry"
        Entry: "Input|thin_film_thickness","FbxPropertyEntry","thinFilmThickness","FbxSemanticEntry"
        Entry: "Input|thin_film_ior","FbxPropertyEntry","thinFilmIOR","FbxSemanticEntry"
        Entry: "Input|specular_roughness_anisotropy","FbxPropertyEntry","specularAnisotropy","FbxSemanticEntry"
        Entry: "Input|geometry_opacity","FbxPropertyEntry","opacity","FbxSemanticEntry"
    }
]=])
        set(shaderLinks [=[    C: "OO",3,2
    C: "OO",3,60
    C: "OO",61,60]=])
        string(REGEX REPLACE "[^\n]*3dsMax\\|(ClassID|Parameters\\|(emission_luminance|thin_film_weight))[^\n]*\n" "" standard "${Physical}")
        string(REPLACE "3dsMax|Parameters|" "Input|" standard "${standard}")
        string(REPLACE "    Material: 3," "${shader}    Material: 3," standard "${standard}")
        string(REPLACE "    C: \"OO\",3,2" "${shaderLinks}" standard "${standard}")
        string(REPLACE "P: \"Input|specular_roughness\"" "P: \"LegacyGloss\",\"Number\",\"\",\"A\",0.125\n            P: \"Input|specular_roughness\"" StandardBindings "${standard}")
        if(StandardBindings STREQUAL standard)
            message(FATAL_ERROR "Failed to add a secondary shader binding")
        endif()
        # A group can start at identity but still own animated keys.
        # The second variant gives it a non-orthogonal child, a static
        # swap and an independent rotation.
        set(group [=[    LayeredTexture: 6, "LayeredTexture::Finish", "" {
        Version: 100
        BlendModes: *1 { a: 5 }
        Alphas: *1 { a: 1 }
        Properties70: {
            P: "Translation","Vector3D","Vector","A",0,0,0
        }
    }
]=])
        set(links [=[    C: "OO",4,6
    C: "OP",6,3,"DiffuseColor"]=])
        string(REPLACE "    AnimationCurveNode: 200" "${group}    AnimationCurveNode: 200" grouped "${SwapMotion}")
        string(REPLACE "    C: \"OP\",4,3,\"DiffuseColor\"" "${links}" grouped "${grouped}")
        string(REPLACE "222,4,\"Translation\"" "222,6,\"Translation\"" MovingGroup "${grouped}")
        set(placement [=[        Version: 100
        Properties70: {
            P: "UVSwap","bool","","A",1
            P: "Translation","Vector3D","Vector","A",0.125,0.0625,0
            P: "Rotation","Vector3D","Vector","A",11,-6,-37
            P: "Scaling","Vector3D","Vector","A",1.25,2.5,1
        }
        BlendModes: *1 { a: 5 }
        Alphas: *1 { a: 1 }
    }
]=])
        set(placed "    LayeredTexture: 6, \"LayeredTexture::Finish\", \"\" {\n${placement}")
        string(REPLACE "${group}" "${placed}" PlacedGroup "${MovingGroup}")
        string(REPLACE "226,4,\"Rotation\"" "226,6,\"Rotation\"" PlacedGroup "${PlacedGroup}")
        if(MovingGroup STREQUAL grouped OR PlacedGroup STREQUAL MovingGroup)
            message(FATAL_ERROR "Failed to isolate FBX parent placement")
        endif()
        # Two distinct samplers share image pixels. The parent moves
        # both, while each child still has its own animated placement.
        set(second [=[    Texture: 8, "Texture::Second","" {
        Type: "TextureVideoClip"
        FileName: "Band.png"
        RelativeFilename: "Band.png"
        Properties70: {
            P: "Translation","Vector3D","Vector","A",0,0,0
            P: "Scaling","Vector3D","Vector","A",2.1,1.52,1
            P: "Rotation","Vector3D","Vector","A",4,12,56
            P: "TextureRotationPivot","Vector3D","Vector","A",0.5,-0.35,0
            P: "TextureScalingPivot","Vector3D","Vector","A",0.1,0.2,0
            P: "UVSet","KString","","","UVSet"
        }
    }
]=])
        set(dualLinks [=[    C: "OO",4,6
    C: "OO",5,8
    C: "OO",8,6]=])
        string(REPLACE "    LayeredTexture: 6," "${second}    LayeredTexture: 6," layers "${PlacedGroup}")
        string(REPLACE "BlendModes: *1 { a: 5 }" "BlendModes: *2 { a: 5,4 }" layers "${layers}")
        string(REPLACE "Alphas: *1 { a: 1 }" "Alphas: *2 { a: 1,0.5 }" layers "${layers}")
        string(REPLACE "    C: \"OO\",4,6" "${dualLinks}" layers "${layers}")
        string(REPLACE "226,6,\"Rotation\"" "226,8,\"Rotation\"" TwoLayers "${layers}")
        if(TwoLayers STREQUAL layers)
            message(FATAL_ERROR "Failed to isolate FBX secondary placement")
        endif()
        # A late animated operand still needs a local pose slot after
        # more static placements than the conventional sampler table.
        # The test checks the transformed UV of every intermediate input.
        set(extraFiles "")
        set(extraLinks "")
        string(REPEAT ",4" 28 extraModes)
        string(REPEAT ",0.5" 28 extraWeights)
        # A second variant animates every extra image independently.
        # All files share pixels but the translations diverge at each key.
        set(extraKeys "")
        set(extraTracks "")
        set(inputKeys [=[    AnimationCurveNode: @control@,"AnimCurveNode::Translation","" {
        Properties70: {
            P: "d|X","Number","","A",0
            P: "d|Y","Number","","A",0
            P: "d|Z","Number","","A",0
        }
    }
    AnimationCurve: @curveId@,"AnimCurve::","" {
        Default: 0
        KeyVer: 4008
        KeyTime: *4 { a: -23093079000,0,23093079000,46186158000 }
        KeyValueFloat: *4 { a: 0,0.@id@,-0.@id@,0.125 }
        KeyAttrFlags: *1 { a: 4 }
        KeyAttrDataFloat: *4 { a: 0,0,0,0 }
        KeyAttrRefCount: *1 { a: 4 }
    }
]=])
        set(inputTracks [=[    C: "OO",@control@,101
    C: "OP",@control@,@id@,"Translation"
    C: "OP",@curveId@,@control@,"d|X"
]=])
        foreach(id RANGE 600 627)
            string(REPLACE "Texture: 8," "Texture: ${id}," layer "${second}")
            string(REPLACE "Texture::Second" "Texture::Image${id}" layer "${layer}")
            string(REPLACE "4,12,56" "4,12,${id}" layer "${layer}")
            string(APPEND extraFiles "${layer}")
            string(APPEND extraLinks "    C: \"OO\",5,${id}\n    C: \"OO\",${id},6\n")
            math(EXPR control "2*${id}")
            math(EXPR curveId "${control}+1")
            string(CONFIGURE "${inputKeys}" keys @ONLY)
            string(CONFIGURE "${inputTracks}" tracks @ONLY)
            string(APPEND extraKeys "${keys}")
            string(APPEND extraTracks "${tracks}")
        endforeach()
        string(REPLACE "222,6,\"Translation\"" "222,8,\"Translation\"" wide "${TwoLayers}")
        string(REPLACE "    LayeredTexture: 6," "${extraFiles}    LayeredTexture: 6," wide "${wide}")
        string(REPLACE "    C: \"OO\",5,8" "${extraLinks}    C: \"OO\",5,8" wide "${wide}")
        string(REPLACE "BlendModes: *2 { a: 5,4 }" "BlendModes: *30 { a: 5,4${extraModes} }" wide "${wide}")
        string(REPLACE "Alphas: *2 { a: 1,0.5 }" "Alphas: *30 { a: 1,0.5${extraWeights} }" WideLayers "${wide}")
        string(REPLACE "    AnimationCurveNode: 200," "${extraKeys}    AnimationCurveNode: 200," keyed "${WideLayers}")
        string(REPLACE "${first}" "${extraTracks}${first}" AnimatedLayers "${keyed}")
        if(WideLayers STREQUAL wide OR WideLayers STREQUAL keyed OR AnimatedLayers STREQUAL keyed)
            message(FATAL_ERROR "Failed to isolate FBX texture layer limits")
        endif()
        # A shared video with identical rest placement can still drive
        # different texture coordinates and inverted scalar channels.
        string(FIND "${original}" "    Texture: 4," textureStart)
        string(FIND "${original}" "    AnimationCurveNode: 200," textureEnd)
        math(EXPR textureLength "${textureEnd}-${textureStart}")
        string(SUBSTRING "${original}" ${textureStart} ${textureLength} diffuse)
        string(REPLACE "Texture: 4," "Texture: 7," matte "${diffuse}")
        string(REPLACE "Texture::Band" "Texture::Matte" matte "${matte}")
        string(REPLACE "${diffuse}" "${diffuse}${matte}" both "${original}")
        set(maskLinks [=[    C: "OO",5,4
    C: "OO",5,7
    C: "OP",7,3,"TransparentColor"]=])
        string(REPLACE "    C: \"OO\",5,4" "${maskLinks}" ColorMotion "${both}")
        set(MaskMotion "${ColorMotion}")
        foreach(node IN ITEMS 222 226 230 234 238)
            string(REPLACE "${node},4," "${node},7," MaskMotion "${MaskMotion}")
        endforeach()
        string(REPLACE "7,3,\"TransparentColor\"" "7,3,\"TransparencyFactor\"" MaskMotion "${MaskMotion}")
        string(FIND "${ColorMotion}" "    C: \"OO\",222,101" end)
        string(SUBSTRING "${ColorMotion}" 0 ${end} placed)
        string(APPEND placed "}\n")
        set(green [=[P: "imfchan","KString","","","g"]=])
        string(REPLACE "P: \"UVSet\"" "${green}\n            P: \"UVSet\"" selected "${matte}")
        string(REPLACE "${matte}" "${selected}" MaskSelector "${placed}")
        if(ColorMotion STREQUAL both OR MaskMotion STREQUAL ColorMotion OR MaskSelector STREQUAL placed)
            message(FATAL_ERROR "Failed to isolate FBX opacity sampling")
        endif()
        # A Principled surface reads color and alpha from two sockets.
        # Reuse the same pixels at identical rest coordinates. Either or
        # both placements can subsequently move, or the mask can request
        # a different channel. The opaque control is a 4x4 red RGBA PNG.
        set(creator [=[Creator: "Blender (stable FBX IO) - 5.0.0 - 4.12.0"]=])
        set(opaque "iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAYAAACp8Z5+AAAAEklEQVR4nGP4z8DwHxkzkC4AADxAH+HggXe0AAAAAElFTkSuQmCC")
        set(Shared "${placed}")
        string(REPLACE "222,4," "222,7," BothMotion "${ColorMotion}")
        string(REGEX REPLACE "Content: , \"[^\"]+\"" "Content: , \"${opaque}\"" Opaque "${Shared}")
        string(REGEX REPLACE "Content: , \"[^\"]+\"" "Content: , \"${opaque}\"" OpaqueMotion "${ColorMotion}")
        if(Opaque STREQUAL Shared OR OpaqueMotion STREQUAL ColorMotion OR BothMotion STREQUAL ColorMotion)
            message(FATAL_ERROR "Failed to construct independent FBX alpha fixtures")
        endif()
        # A texture on Principled Base Color does not connect its alpha
        # output. Retain the authored scalar socket, including keyed values.
        set(AlphaMotion "${original}")
        string(REPLACE "    C: \"OP\",212,3,\"TransparencyFactor\"" "" AlphaOne "${original}")
        set(transparency [=[P: "TransparencyFactor", "Number", "", "A",0]=])
        string(REPLACE "${transparency}" "${transparency}.5" AlphaHalf "${AlphaOne}")
        if(AlphaOne STREQUAL original OR AlphaHalf STREQUAL AlphaOne)
            message(FATAL_ERROR "Failed to isolate the Blender scalar alpha socket")
        endif()
        foreach(card IN ITEMS Shared Opaque OpaqueMotion ColorMotion MaskMotion MaskSelector BothMotion
                              AlphaMotion AlphaOne AlphaHalf)
            string(REPLACE "FBXVersion: 7400" "FBXVersion: 7400\n    ${creator}" Blender${card} "${${card}}")
        endforeach()
        foreach(variant IN ITEMS Swap SwapMotion SwapOnly Physical LuminanceOnly StandardBindings
                                 MovingGroup PlacedGroup TwoLayers WideLayers AnimatedLayers
                                 BlenderAlphaOne BlenderAlphaHalf BlenderAlphaMotion
                                 ColorMotion MaskMotion MaskSelector BlenderShared BlenderOpaque
                                 BlenderOpaqueMotion BlenderColorMotion BlenderMaskMotion BlenderMaskSelector BlenderBothMotion)
            set(folder "${scratch}/${variant}")
            file(MAKE_DIRECTORY "${folder}")
            file(WRITE "${folder}/Card.fbx" "${${variant}}")
            run("${importer}" convert-fbx "${folder}/Card.fbx" "${folder}/Converted" --size 64)
            run("${importer}" create "${folder}/Converted/Source.gltf" "${folder}/Project" --size 64 --density 0)
            set(matte "")
            if(variant STREQUAL "BlenderShared")
                set(matte shared)
            elseif(variant STREQUAL "BlenderOpaque")
                set(matte opaque)
            elseif(variant STREQUAL "BlenderOpaqueMotion")
                set(matte separate-opaque)
            elseif(variant STREQUAL "BlenderAlphaOne")
                set(matte scalar-opaque)
            elseif(variant STREQUAL "BlenderAlphaHalf" OR variant STREQUAL "BlenderAlphaMotion")
                set(matte scalar)
            elseif(variant MATCHES "^Blender")
                set(matte separate)
            endif()
            run("${reference}" "${folder}/Card.fbx" "${folder}/Project" "${folder}/Repacked" ${matte})
            if(variant STREQUAL "TwoLayers" OR variant STREQUAL "AnimatedLayers")
                # Force the first animated operand onto its mesh stream
                # even though its normal slot fits. Keep the same FBX as
                # the independent reference for every sampled pose.
                file(READ "${folder}/Converted/Source.gltf" converted)
                string(JSON direct SET "${converted}" materials 0 extensions COSMIC_material_maps
                       expressions baseColorTexture 1 direct true)
                file(WRITE "${folder}/Converted/Direct.gltf" "${direct}")
                run("${importer}" create "${folder}/Converted/Direct.gltf" "${folder}/Direct" --size 64 --density 0)
                run("${reference}" "${folder}/Card.fbx" "${folder}/Direct" "${folder}/DirectPack" direct)
            endif()
        endforeach()
    elseif(lightsOnly)
        set(source "${CMAKE_CURRENT_LIST_DIR}/FbxLightRig.fbx")
        file(READ "${source}" original)
        # One clip-only edit and one inactive spotlight default. The former
        # must preserve the skeleton identity, the latter must change it.
        string(REPLACE "0,1,2,3,3,4,0" "0,1,2,3,3,4,1" ChangedKey "${original}")
        string(REPLACE "\"A\",280" "\"A\",275" ChangedRest "${original}")
        foreach(variant IN ITEMS ChangedKey ChangedRest)
            set(folder "${scratch}/${variant}")
            file(MAKE_DIRECTORY "${folder}")
            file(WRITE "${folder}/FbxLightRig.fbx" "${${variant}}")
            run("${importer}" convert-fbx "${folder}/FbxLightRig.fbx" "${folder}/Converted" --size 64)
            run("${importer}" create "${folder}/Converted/Source.gltf" "${folder}/Project" --size 64 --density 0)
            list(APPEND option "${folder}/Project")
        endforeach()
        # One animated and one static light reference the same image.
        # The source is intentionally wider than the working layer.
        set(folder "${scratch}/Projected")
        file(MAKE_DIRECTORY "${folder}")
        run("${reference}" --write-projection "${folder}/Aperture.bmp")
        set(beam [=[P: "FileName", "KString", "", "", "Aperture.bmp"]=])
        string(REPLACE "P: \"DrawGroundProjection\"" "${beam}\n            P: \"DrawGroundProjection\"" projected "${original}")
        string(REPLACE "P: \"HotSpot\"" "${beam}\n            P: \"HotSpot\"" projected "${projected}")
        file(WRITE "${folder}/Projected.fbx" "${projected}")
        run("${importer}" convert-fbx "${folder}/Projected.fbx" "${folder}/Converted" --size 64)
        run("${importer}" create "${folder}/Converted/Source.gltf" "${folder}/Project" --size 64 --density 0)
        run("${reference}" "${folder}/Projected.fbx" "${folder}/Project" --projected)
    else()
        set(source "${CMAKE_CURRENT_LIST_DIR}/FbxVisibility.fbx")
        set(option --visibility)
    endif()
    run("${importer}" convert-fbx "${source}" "${scratch}/Converted" --size 64)
    run("${importer}" create "${scratch}/Converted/Source.gltf" "${scratch}/Project" --size 64 --density 0)
    run("${reference}" "${source}" "${scratch}/Project" ${option})
    file(REMOVE_RECURSE "${scratch}")
    return()
endif()
foreach(fixture IN ITEMS Curves Transforms Drivers)
    set(source "${CMAKE_CURRENT_LIST_DIR}/FbxMorph${fixture}.fbx")
    set(folder "${scratch}/${fixture}")
    file(MAKE_DIRECTORY "${folder}")
    run("${importer}" convert-fbx "${source}" "${folder}/Converted" --size 64)
    run("${importer}" character "${folder}/Converted/Source.gltf" "${folder}/Cooked" --size 64 --density 0)
    run("${reference}" "${source}" "${folder}/Cooked")
    run("${importer}" create "${folder}/Converted/Source.gltf" "${folder}/Project" --size 64 --density 0)
    run("${reference}" "${source}" "${folder}/Project")
endforeach()
set(output "${scratch}/Scale")
include("${CMAKE_CURRENT_LIST_DIR}/FbxMorphSingularProbe.cmake")
file(REMOVE_RECURSE "${scratch}")
