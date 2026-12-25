# Called by the headless FBX comparison. Also runnable in isolation.
# cmake -Dimporter=... -Dreference=... -Doutput=<unused-path> -P <this-file>
cmake_minimum_required(VERSION 3.24)
if(NOT EXISTS "${importer}" OR NOT EXISTS "${reference}" OR NOT output OR EXISTS "${output}")
    message(FATAL_ERROR "Supply the importer, reference executable and a new output directory")
endif()
file(READ "${CMAKE_CURRENT_LIST_DIR}/FbxMorphCurves.fbx" base)
string(REPLACE "\r\n" "\n" base "${base}")
set(properties [=[
        Version: 232
        Properties70: {
            P: "Lcl Translation", "Lcl Translation", "", "A",0,0,0
            P: "Lcl Rotation", "Lcl Rotation", "", "A",0,0,0
            P: "Lcl Scaling", "Lcl Scaling", "", "A",1,1,1
            P: "RotationPivot", "Vector3D", "Vector", "",0.5,0,0
            P: "ScalingPivot", "Vector3D", "Vector", "",0.1,0.2,0.3
            P: "ScalingOffset", "Vector3D", "Vector", "",0.025,0,-0.05
            P: "RotationOffset", "Vector3D", "Vector", "",-0.125,0.25,0
            P: "RotationActive", "bool", "", "",1
            P: "RotationOrder", "enum", "", "",0
            P: "PreRotation", "Vector3D", "Vector", "",14,2,-5
            P: "PostRotation", "Vector3D", "Vector", "",0,19,23
        }]=])
string(REPLACE "        Version: 232" "${properties}" base "${base}")
set(rotation [=[
    AnimationCurveNode: 402, "AnimCurveNode::Lcl Rotation", "" {
        Properties70: {
            P: "d|X", "Number", "", "A",0
            P: "d|Y", "Number", "", "A",0
            P: "d|Z", "Number", "", "A",0
        }
    }
    AnimationCurve: 302, "AnimCurve::", "" {
        Default: 0
        KeyVer: 4008
        KeyTime: *3 { a: 46186158000,80825776500,92372316000 }
        KeyValueFloat: *3 { a: 0,135,90 }
        KeyAttrFlags: *3 { a: 4,2,4 }
        KeyAttrDataFloat: *12 { a: 0,0,0,0,0,0,0,0,0,0,0,0 }
        KeyAttrRefCount: *3 { a: 1,1,1 }
    }
]=])
set(rotateLinks [=[
    C: "OO",402,101
    C: "OP",402,2,"Lcl Rotation"
    C: "OP",302,402,"d|Z"
]=])
set(scaling [=[
    AnimationCurveNode: 403, "AnimCurveNode::Lcl Scaling", "" {
        Properties70: {
            P: "d|X", "Number", "", "A",1
            P: "d|Y", "Number", "", "A",1
            P: "d|Z", "Number", "", "A",1
        }
    }
    AnimationCurve: 303, "AnimCurve::", "" {
        Default: 1
        KeyVer: 4008
        KeyTime: *4 { a: 46186158000,57732697500,63505967250,92372316000 }
        KeyValueFloat: *4 { a: @values@ }
        KeyAttrFlags: *4 { a: @modes@ }
        KeyAttrDataFloat: *16 { a: 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 }
        KeyAttrRefCount: *4 { a: 1,1,1,1 }
    }
]=])
set(scaleLinks [=[
    C: "OO",403,101
    C: "OP",403,2,"Lcl Scaling"
    C: "OP",303,403,"d|Y"
]=])

# Move the animated transform onto a joint, with one full weight per
# control point. Its bind matrix stays invertible even at a hidden pose.
set(skin [=[
    Model: 5, "Model::Panel", "Mesh" {
        Version: 232
    }
    Deformer: 6, "Deformer::Skin", "Skin" {
        Version: 101
        SkinningType: "Linear"
    }
    Deformer: 7, "SubDeformer::Joint", "Cluster" {
        Version: 100
        Indexes: *9 { a: 0,1,2,3,4,5,6,7,8 }
        Weights: *9 { a: 1,1,1,1,1,1,1,1,1 }
        Transform: *16 { a: 1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1 }
        TransformLink: *16 { a: 1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1 }
    }
]=])
set(skinLinks [=[
    C: "OO",5,0
    C: "OO",6,1
    C: "OO",7,6
    C: "OO",2,7
]=])

# A reflected or collapsed animated joint and four static joints exercise
# pure DQ, fractional DQ and the unweighted fallback on a progressive mesh.
set(extraJoint [=[
    Model: @joint@, "Model::Holder@joint@", "LimbNode" {
        Version: 232
        Properties70: {
            P: "Lcl Translation", "Lcl Translation", "", "A",0.125,-0.25,0
            P: "Lcl Rotation", "Lcl Rotation", "", "A",@jointRotation@
            P: "InheritType", "enum", "", "",1
        }
    }
    Deformer: @cluster@, "SubDeformer::Extra@joint@", "Cluster" {
        Version: 100
        Indexes: *8 { a: 1,2,3,4,5,6,7,8 }
        Weights: *8 { a: 0.2,0.3,0.4,0.5,0.6,0.7,0.8,0.9 }
        Transform: *16 { a: @jointBind@ }
        TransformLink: *16 { a: 1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1 }
    }
]=])
set(extraLinks [=[
    C: "OO",@joint@,@jointParent@
    C: "OO",@cluster@,6
    C: "OO",@jointLink@,@cluster@
]=])
function(makeSkin kind)
    set(body "${skin}")
    set(connections "${skinLinks}")
    if(NOT kind STREQUAL "Skinned")
        string(REPLACE [[SkinningType: "Linear"]] [[SkinningType: "DualQuaternion"]] body "${body}")
        string(REPLACE "1,1,1,1,1,1,1,1,1" "0,1,1,1,1,1,1,1,1" body "${body}")
        if(kind STREQUAL "SkinnedBlend")
            string(REPLACE [[SkinningType: "DualQuaternion"]] [[SkinningType: "Blend"
        Indexes: *9 { a: 0,1,2,3,4,5,6,7,8 }
        BlendWeights: *9 { a: 0.875,0,0.25,0.5,0.75,1,0.625,0.375,0.125 }]] body "${body}")
        endif()
        set(halfTurns -90 -135 -105)
        foreach(i RANGE 0 3)
            math(EXPR joint "701+${i}")
            math(EXPR cluster "801+${i}")
            math(EXPR angle "-62+37*${i}")
            set(jointRotation "18,-25,${angle}")
            set(jointBind "1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1")
            set(jointParent 0)
            set(jointLink "${joint}")
            if(kind MATCHES "^SkinnedHalf" AND i LESS 3)
                list(GET halfTurns "${i}" angle)
                if(kind STREQUAL "SkinnedHalfBind")
                    # Offset the local rotation by its 30-degree bind.
                    math(EXPR angle "${angle}-30")
                    set(c 0.8660254037844387)
                    set(s 0.49999999999999994)
                    set(jointBind "${c},${s},0,0,-${s},${c},0,0,0,0,1,0,0,0,0,1")
                endif()
                set(jointRotation "0,0,${angle}")
            elseif(kind MATCHES "^SkinnedParent")
                set(jointParent 2)
            elseif(kind STREQUAL "SkinnedShared" AND i EQUAL 0)
                # A second cluster on the same bone with its own offset.
                set(jointLink 2)
                set(jointBind "1,0,0,0,0,1,0,0,0,0,1,0,0.25,0.5,-0.75,1")
            endif()
            string(CONFIGURE "${extraJoint}" record @ONLY)
            string(CONFIGURE "${extraLinks}" links @ONLY)
            string(APPEND body "${record}")
            string(APPEND connections "${links}")
        endforeach()
    endif()
    set(skinBody "${body}" PARENT_SCOPE)
    set(skinConnections "${connections}" PARENT_SCOPE)
endfunction()

# Verify the SDK's all-deformer traversal using separate cluster arrays.
# Each rig has an unweighted point and a non-identity mesh transform.
function(makeCombinedSkin kind)
    set(body "${skin}")
    set(connections "${skinLinks}")
    string(REPLACE [[Model: 5, "Model::Panel", "Mesh" {]] [[Model: 5, "Model::Panel", "Mesh" {
        Properties70: {
            P: "Lcl Translation", "Lcl Translation", "", "A",0.125,0.125,0.375
            P: "Lcl Rotation", "Lcl Rotation", "", "A",-20,5,0
        }]] body "${body}")
    set(mode Normalize)
    set(primary "0,1,1,1,1,1,1,1,1")
    set(secondary "0.2,0.3,0.4,0.5,0.6,0.7,0.8,0.9")
    set(last 3)
    if(kind MATCHES "^SkinnedGroupsDQ")
        set(last 0)
        set(primary "0,1,0,0.75,0.5,0.25,0.5,0.25,0.875")
        set(secondary "0,1,0.25,0.5,0.75,0.5,0.75,0.125")
        if(kind MATCHES "DQ(Blend|RunningBlend|RunningAdd|RunningAddCross|RunningAddLinkedBlend)$")
            string(REPLACE [[SkinningType: "Linear"]] [[SkinningType: "Blend"
        Indexes: *9 { a: 0,1,2,3,4,5,6,7,8 }
        BlendWeights: *9 { a: 0.875,0,0.25,0.5,0.75,1,0.625,0.375,0.125 }]] body "${body}")
        else()
            string(REPLACE [[SkinningType: "Linear"]] [[SkinningType: "DualQuaternion"]] body "${body}")
        endif()
        if(kind STREQUAL "SkinnedGroupsDQPair")
            set(last 1)
        elseif(kind MATCHES "DQRunning")
            set(last 3)
            set(primary "0,1,1,1,1,1,1,1,1")
            set(secondary "0.2,0.3,0.4,0.5,0.6,0.7,0.8,0.9")
            if(kind STREQUAL "SkinnedGroupsDQRunningBlend")
                set(mode Total1)
            elseif(kind MATCHES "^SkinnedGroupsDQRunningAdd")
                set(mode Additive)
            endif()
        endif()
    elseif(kind MATCHES "^SkinnedGroupsAddProduct")
        set(mode Additive)
    elseif(kind MATCHES "^SkinnedGroupsNegativeResidual")
        set(mode Total1)
    elseif(kind MATCHES "^SkinnedGroupsTotal")
        set(primary "0,0.125,0.25,0.5,0.5,0.25,0.375,0.25,0.5")
        set(secondary "0.125,0.0625,0.125,0.03125,0.125,0.0625,0,0.0625")
        set(mode Total1)
    elseif(kind STREQUAL "SkinnedGroupsAdd" OR kind STREQUAL "SkinnedGroupsAddLinked")
        set(last 0)
        set(primary "0,0.75,0,0.5,0,0.25,0,0.125,0")
        set(secondary "0,0.125,0,0.5,0,0.625,0,0.75")
        set(mode Additive)
    endif()
    string(REPLACE "1,1,1,1,1,1,1,1,1" "${primary}" body "${body}")
    string(APPEND body [=[
    Deformer: 600, "Deformer::Independent", "Skin" {
        Version: 101
        SkinningType: "Linear"
    }
]=])
    string(APPEND connections "    C: \"OO\",600,1\n")
    foreach(i RANGE 0 ${last})
        math(EXPR joint "701+${i}")
        math(EXPR cluster "801+${i}")
        math(EXPR angle "-62+37*${i}")
        set(jointRotation "18,-25,${angle}")
        set(jointBind "1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1")
        set(jointParent 0)
        set(jointLink "${joint}")
        set(weights "${secondary}")
        # A nonzero cluster zero starts a new DQ sum. Force that reset
        # only at point 2 so other points combine both deformers.
        if(kind MATCHES "DQRunning")
            # Four overlapping rotations with a changing running sign,
            # a residual outside [0,1], and a partial second-skin reset.
            if(i EQUAL 0)
                set(weights "0,0,0,0,0,0.25,0.5,0.75")
            elseif(i EQUAL 1)
                set(jointRotation "0,0,-122")
            elseif(i EQUAL 2)
                set(jointRotation "0,0,135")
            else()
                set(jointRotation "0,0,-141")
            endif()
        elseif(kind STREQUAL "SkinnedGroupsDQPair")
            if(i EQUAL 0)
                set(weights "0,1,0,0,0,0,0,0")
            else()
                set(weights "0,0,0.25,0.5,0.75,0.5,0.75,0.125")
            endif()
        endif()
        string(CONFIGURE "${extraJoint}" record @ONLY)
        string(REPLACE "0.2,0.3,0.4,0.5,0.6,0.7,0.8,0.9" "${weights}" record "${record}")
        string(CONFIGURE "${extraLinks}" links @ONLY)
        string(REPLACE "${cluster},6" "${cluster},600" links "${links}")
        string(APPEND body "${record}")
        string(APPEND connections "${links}")
    endforeach()
    if(kind MATCHES "Single$")
        # Same link arithmetic is required even with just one modifier.
        string(REPLACE [[C: "OO",600,1]] "" connections "${connections}")
        foreach(id RANGE 801 804)
            string(REPLACE "${id},600" "${id},6" connections "${connections}")
        endforeach()
    endif()
    string(REPLACE "Version: 100" "Version: 100\n        Mode: \"${mode}\"" body "${body}")
    set(skinBody "${body}" PARENT_SCOPE)
    set(skinConnections "${connections}" PARENT_SCOPE)
endfunction()

# Direct is an ordinary LINEAR scale. Cross adds a rotating pivot to use
# the transform extension. Both hit zero at 1/8 s. Explicit keys zero at
# 1/4 s, and Jump steps between signs without ever reaching zero.
set(failures "")
file(MAKE_DIRECTORY "${output}")
# Remove all shape and animation records to test true static scene nodes.
string(FIND "${base}" "    Geometry: 11," stop)
if(stop LESS 0)
    message(FATAL_ERROR "No first shape in the FBX fixture")
endif()
string(SUBSTRING "${base}" 0 ${stop} stationary)
string(APPEND stationary [=[}
Connections: {
    C: "OO",1,2
    C: "OO",2,0
    C: "OO",3,2
    C: "OO",4,2
}
]=])
foreach(kind IN ITEMS Direct CloseKeys Cross Explicit Jump Rest Skinned SkinnedDual SkinnedBlend SkinnedShared
                      SkinnedHalfTurn SkinnedHalfBind SkinnedHalfRest SkinnedHalfNoKeys SkinnedParent SkinnedParentZero
                      SkinnedGroups SkinnedGroupsTotal SkinnedGroupsAdd
                      SkinnedGroupsDQ SkinnedGroupsDQPair SkinnedGroupsDQBlend
                      SkinnedGroupsAddProduct SkinnedGroupsNegativeResidual
                      SkinnedGroupsAddProductSingle SkinnedGroupsTotalSingle SkinnedGroupsAddProductMetadata
                      SkinnedGroupsDQRunning SkinnedGroupsDQRunningBlend SkinnedGroupsDQRunningAdd
                      SkinnedGroupsAddProductCross SkinnedGroupsDQRunningAddCross
                      SkinnedGroupsDQRunningGeometry SkinnedGroupsNegativeResidualZero
                      SkinnedGroupsAddLinked SkinnedGroupsAddProductLinked SkinnedGroupsAddProductLinkedScale
                      SkinnedGroupsAddProductLinkedPose SkinnedGroupsAddProductLinkedName
                      SkinnedGroupsAddProductLinkedCancel SkinnedGroupsAddProductCancel
                      SkinnedGroupsDQRunningAddLinked SkinnedGroupsDQRunningAddLinkedBlend
                      SkinnedGroupsAddProductLinkedNested SkinnedGroupsDQRunningAddLinkedNested
                      SkinnedGroupsAddProductLinkedWeights SkinnedGroupsDQRunningAddLinkedWeights
                      StaticPoint StaticLine StaticPlane
                      MorphGrid MorphClock GeometricIdentity GeometricRest GeometricTranslation GeometricInherited)
    set(values "1,-1,1,1")
    set(modes "4,4,4,4")
    if(kind MATCHES "^SkinnedHalf")
        set(values "1,1,1,1")
    elseif(kind STREQUAL "SkinnedParentZero")
        set(values "1,0,1.25,1")
    elseif(kind STREQUAL "Explicit")
        set(values "1,0,1,1")
    elseif(kind STREQUAL "Jump")
        set(modes "2,2,2,4")
    elseif(kind STREQUAL "Rest" OR kind STREQUAL "Skinned" OR kind STREQUAL "SkinnedDual")
        set(values "0,1,0,1")
    endif()
    string(CONFIGURE "${scaling}" tracks @ONLY)
    set(links "${scaleLinks}")
    if(kind STREQUAL "CloseKeys")
        # A ten-nanosecond ramp straddles the boundary between two nearby
        # float times. Its keys stay distinct but rounding moves both.
        string(REPLACE "57732697500,63505967250" "69161907253,69161907715" tracks "${tracks}")
    elseif(NOT kind STREQUAL "Direct")
        string(PREPEND tracks "${rotation}")
        string(PREPEND links "${rotateLinks}")
    endif()
    if(kind MATCHES "^SkinnedGroupsDQ" AND NOT kind MATCHES "DQRunning")
        set(tracks "${rotation}")
        set(links "${rotateLinks}")
    endif()
    string(REPLACE "}\nConnections: {\n" "${tracks}}\nConnections: {\n${links}" data "${base}")
    if(data STREQUAL base)
        message(FATAL_ERROR "The source fixture no longer has the expected connection block")
    endif()
    if(kind MATCHES "^Morph")
        # A single linear shape driver isolates the ordinary glTF route
        # and a matching clock whose narrow ramp needs native timing.
        set(data "${base}")
        foreach(connection IN ITEMS 21,20 23,20 24,20 111,101 113,101 102,100)
            string(REPLACE "    C: \"OO\",${connection}\n" "" data "${data}")
        endforeach()
        string(REPLACE "2,258,4,2,4" "4,4,4,4,4" data "${data}")
        if(kind STREQUAL "MorphClock")
            string(REPLACE "57732697500,69279237000" "69161907253,69161907715" data "${data}")
        endif()
    endif()
    if(kind STREQUAL "Rest" OR kind STREQUAL "Skinned" OR kind STREQUAL "SkinnedDual")
        # Hide at rest and at an interior key, with a reveal after each.
        string(REPLACE [[P: "Lcl Scaling", "Lcl Scaling", "", "A",1,1,1]]
                       [[P: "Lcl Scaling", "Lcl Scaling", "", "A",0,0,0]] data "${data}")
        string(REPLACE [[C: "OP",303,403,"d|Y"]]
                       [[C: "OP",303,403,"d|Y"
    C: "OP",303,403,"d|X"
    C: "OP",303,403,"d|Z"]] data "${data}")
    endif()
    if(kind MATCHES "^Skinned")
        string(REPLACE [["Model::Plate", "Mesh"]] [["Model::Plate", "LimbNode"]] data "${data}")
        foreach(item IN ITEMS 1 3 4)
            string(REPLACE "C: \"OO\",${item},2\n" "C: \"OO\",${item},5\n" data "${data}")
        endforeach()
        if(kind MATCHES "^SkinnedHalf")
            # At 1/4, 5/12 and 1/2 s three joint pairs are exactly half
            # a turn apart. Sampling either side by one nanosecond must
            # preserve the correct quaternion hemisphere even when the
            # corresponding float matrices are identical.
            string(REPLACE "14,2,-5" "0,0,0" data "${data}")
            string(REPLACE "0,19,23" "0,0,0" data "${data}")
            if(kind STREQUAL "SkinnedHalfRest" OR kind STREQUAL "SkinnedHalfNoKeys")
                # The default local angle differs from the first key.
                string(REPLACE [[P: "Lcl Rotation", "Lcl Rotation", "", "A",0,0,0]]
                               [[P: "Lcl Rotation", "Lcl Rotation", "", "A",0,0,75]] data "${data}")
            endif()
        elseif(kind MATCHES "^SkinnedParent")
            # A rotated child of a collapsed parent still has three
            # nonzero columns. Check the handedness at a scale crossing
            # and at an explicitly keyed zero.
            string(REPLACE [[C: "OP",303,403,"d|Y"]] [[C: "OP",303,403,"d|Z"]] data "${data}")
        endif()
        if(kind MATCHES "^SkinnedGroups")
            makeCombinedSkin("${kind}")
            if(kind MATCHES "Linked")
                # A non-joint reference has its own animation and geometric
                # offset. Link it to one cluster and, for the DQ variants,
                # to the final operation of the independent modifier too.
                string(APPEND skinBody [=[
    Model: 720, "Model::Relative", "Null" {
        Version: 232
        Properties70: {
            P: "Lcl Translation", "Lcl Translation", "", "A",-0.25,0.5,0.125
            P: "Lcl Rotation", "Lcl Rotation", "", "A",5,-18,12
            P: "GeometricRotation", "Vector3D", "", "A",0,15,0
            P: "GeometricTranslation", "Vector3D", "", "A",0.125,0.625,-0.5
        }
    }
]=])
                string(APPEND skinConnections "    C: \"OO\",720,0\n")
                string(REPLACE [[402,2,"Lcl Rotation"]] [[402,720,"Lcl Rotation"]] data "${data}")
                set(matrix "*16 { a: 0,1,0,0,-0.5,0,0,0,0,0,1,0,0.5,-0.5,0.25,1 }")
                set(bind "TransformAssociateModel: ${matrix}")
                set(link [[C: "OO",720,7]])
                if(kind MATCHES "LinkedPose$")
                    set(bind "")
                    string(APPEND skinBody "
    Pose: 721, \"Pose::Initial\", \"BindPose\" {
        Type: \"BindPose\"
        Version: 100
        NbPoseNodes: 1
        PoseNode: {
            Node: 720
            Matrix: ${matrix}
        }
    }
")
                elseif(kind MATCHES "LinkedName$")
                    set(link "")
                    set(bind "AssociateModel: \"Model::Relative\" { Transform: ${matrix} }")
                elseif(kind MATCHES "LinkedScale$")
                    set(link [[C: "OP",720,7,"AssociateModel"]])
                    string(REPLACE [[403,2,"Lcl Scaling"]] [[403,720,"Lcl Scaling"]] data "${data}")
                elseif(kind MATCHES "DQRunning")
                    set(link [[C: "PO",7,"AssociateModel",720
    C: "OO",720,804]])
                    set(extra [[Deformer: 804, "SubDeformer::Extra704", "Cluster" {]])
                    string(REPLACE "${extra}" "${extra}\n        ${bind}" skinBody "${skinBody}")
                endif()
                set(primary [[Deformer: 7, "SubDeformer::Joint", "Cluster" {]])
                string(REPLACE "${primary}" "${primary}\n        ${bind}" skinBody "${skinBody}")
                string(APPEND skinConnections "    ${link}\n")
                if(kind MATCHES "LinkedWeights$")
                    # Signed partial displacement, overshoot, and a final
                    # DQ link too small to survive normalized float weights.
                    string(FIND "${skinBody}" "Deformer: 804," split)
                    string(SUBSTRING "${skinBody}" 0 ${split} earlier)
                    string(SUBSTRING "${skinBody}" ${split} -1 final)
                    string(REPLACE "0.2,0.3,0.4,0.5,0.6,0.7,0.8,0.9"
                                   "-0.25,1e-50,1e-175,1.25,0,-0.5,0.125,0.5" final "${final}")
                    set(skinBody "${earlier}${final}")
                elseif(kind MATCHES "LinkedNested$")
                    # The child has a nonzero rotation as its parent
                    # crosses zero on Y. Avoid inverting floating residue.
                    string(REPLACE [[C: "OO",720,0]] [[C: "OO",720,2]] skinConnections "${skinConnections}")
                endif()
            elseif(kind STREQUAL "SkinnedGroupsAddProductMetadata")
                # A writer may include an armature bind matrix on each
                # cluster while leaving the associate node unconnected.
                string(REPLACE [[Mode: "Additive"]] [[Mode: "Additive"
        TransformAssociateModel: *16 { a: 1,0,0,0,0,1,0,0,0,0,1,0,0.5,-0.5,0.25,1 }]] skinBody "${skinBody}")
            elseif(kind MATCHES "^SkinnedGroups.*Cross$")
                # Put the crossing on the mesh frame. Repeated inverse
                # scales exercise precision across several orders of magnitude.
                string(REPLACE [[403,2,"Lcl Scaling"]] [[403,5,"Lcl Scaling"]] data "${data}")
            elseif(kind STREQUAL "SkinnedGroupsDQRunningGeometry")
                string(REPLACE [[P: "Lcl Translation", "Lcl Translation", "", "A",0.125,0.125,0.375]]
                               [[P: "Lcl Translation", "Lcl Translation", "", "A",0.125,0.125,0.375
            P: "GeometricRotation", "Vector3D", "Vector", "",12,-30,45
            P: "GeometricTranslation", "Vector3D", "Vector", "",-0.15,0.3,0.7]] skinBody "${skinBody}")
            elseif(kind STREQUAL "SkinnedGroupsNegativeResidualZero")
                string(REPLACE [[P: "Lcl Translation", "Lcl Translation", "", "A",0.125,0.125,0.375]]
                               [[P: "Lcl Translation", "Lcl Translation", "", "A",0.125,0.125,0.375
            P: "Lcl Scaling", "Lcl Scaling", "", "A",-1,0,1]] skinBody "${skinBody}")
            endif()
            if(kind MATCHES "Cancel$")
                # The rounded forms of two 32 metre translations disagree
                # by several micrometres when combined. Keep the true bind
                # cancellation, including when there is no associate.
                set(origin "-32.0000023")
                if(kind MATCHES "Linked")
                    set(origin "-32.0000014")
                    string(REPLACE [[0,1,0,0,-0.5,0,0,0,0,0,1,0,0.5,-0.5,0.25,1]]
                                   [[1,0,0,0,0,1,0,0,0,0,1,0,32.0000014,0,0,1]] skinBody "${skinBody}")
                    string(REPLACE "-0.25,0.5,0.125" "32.0000014,0,0" skinBody "${skinBody}")
                    string(REPLACE "5,-18,12" "0,0,0" skinBody "${skinBody}")
                    string(REPLACE "0,15,0" "0,0,0" skinBody "${skinBody}")
                    string(REPLACE "0.125,0.625,-0.5" "0,0,0" skinBody "${skinBody}")
                endif()
                string(REPLACE [[P: "Lcl Translation", "Lcl Translation", "", "A",0,0,0]]
                               "P: \"Lcl Translation\", \"Lcl Translation\", \"\", \"A\",${origin},0,0" data "${data}")
                foreach(offset IN ITEMS "0.5,0,0" "0.1,0.2,0.3" "0.025,0,-0.05" "-0.125,0.25,0" "14,2,-5" "0,19,23")
                    string(REPLACE "\"Vector\", \"\",${offset}" "\"Vector\", \"\",0,0,0" data "${data}")
                endforeach()
                foreach(node IN ITEMS 2 720)
                    string(REPLACE "402,${node},\"Lcl Rotation\"" [[402,701,"Lcl Rotation"]] data "${data}")
                    string(REPLACE "403,${node},\"Lcl Scaling\"" [[403,701,"Lcl Scaling"]] data "${data}")
                endforeach()
                string(REPLACE "0.125,0.125,0.375" "0,0,0" skinBody "${skinBody}")
                string(REPLACE "-20,5,0" "0,0,0" skinBody "${skinBody}")
                string(REPLACE "0.2,0.3,0.4,0.5,0.6,0.7,0.8,0.9" "0,0,0,0,0,0,0,1" skinBody "${skinBody}")
                string(FIND "${skinBody}" "Deformer: 600," split)
                string(SUBSTRING "${skinBody}" 0 ${split} firstSkin)
                string(SUBSTRING "${skinBody}" ${split} -1 restSkins)
                string(REPLACE [[Transform: *16 { a: 1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1 }]]
                               [[Transform: *16 { a: 1,0,0,0,0,1,0,0,0,0,1,0,32.0000014,0,0,1 }]] firstSkin "${firstSkin}")
                string(REPLACE [[TransformLink: *16 { a: 1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1 }]]
                               [[TransformLink: *16 { a: 1,0,0,0,0,1,0,0,0,0,1,0,-32.0000014,0,0,1 }]] firstSkin "${firstSkin}")
                set(skinBody "${firstSkin}${restSkins}")
            endif()
        else()
            makeSkin("${kind}")
        endif()
        string(REPLACE "}\nConnections: {\n" "${skinBody}}\nConnections: {\n${skinConnections}" data "${data}")
        if(kind STREQUAL "SkinnedHalfNoKeys")
            # Exercise the same static rotation pair without any animation
            # stack. Preserve the skin, morph targets and default weights.
            string(FIND "${data}" "    AnimationStack:" first)
            string(FIND "${data}" "    Model: 5," last)
            if(first LESS 0 OR last LESS_EQUAL first)
                message(FATAL_ERROR "Missing expected animation and skin blocks")
            endif()
            string(SUBSTRING "${data}" 0 "${first}" before)
            string(SUBSTRING "${data}" "${last}" -1 after)
            string(REGEX REPLACE "    C: \"O[PO]\",[1-4][0-9][0-9],[^\n]*\n" "" data "${before}${after}")
        endif()
    endif()
    if(kind MATCHES "^Geometric")
        # A geometric offset affects the vertices alone. Preserve the pivot,
        # ordinary local TRS and progressive shape curves on the parent rig.
        set(channel "GeometricRotation")
        if(kind STREQUAL "GeometricTranslation")
            set(channel "GeometricTranslation")
            # Use meter distances for this translation track.
            string(REPLACE "0,135,90" "0,1.35,0.9" data "${data}")
        endif()
        string(REPLACE [[C: "OP",402,2,"Lcl Rotation"]]
                       "C: \"OP\",402,2,\"${channel}\"" data "${data}")
        string(REPLACE [[C: "OP",403,2,"Lcl Scaling"]]
                       [[C: "OP",403,2,"GeometricScaling"]] data "${data}")
        if(NOT kind STREQUAL "GeometricIdentity")
            set(offset [=[
            P: "GeometricTranslation", "Vector3D", "", "A",0.125,-0.5,0.25
            P: "GeometricRotation", "Vector3D", "", "A",18,-25,0
            P: "GeometricScaling", "Vector3D", "", "A",1,0,-1
            P: "InheritType", "enum", "", "",0
            P: "RotationPivot"]=])
            string(REPLACE [[            P: "RotationPivot"]] "${offset}" data "${data}")
        endif()
        if(kind STREQUAL "GeometricInherited")
            set(holder [=[
    Model: 700, "Model::Holder", "Null" {
        Version: 232
        Properties70: {
            P: "Lcl Scaling", "Lcl Scaling", "", "A",-1,0.75,1.25
        }
    }
]=])
            string(REPLACE "}\nConnections: {\n" "${holder}}\nConnections: {\n" data "${data}")
            string(REPLACE [[C: "OO",2,0]] [[C: "OO",2,700
    C: "OO",700,0]] data "${data}")
        endif()
    endif()
    if(kind MATCHES "^Static")
        set(dimensions "0,0,0")
        if(kind STREQUAL "StaticPlane")
            set(dimensions "-1,2,0")
        elseif(kind STREQUAL "StaticLine")
            set(dimensions "1,0,0")
        endif()
        string(REPLACE [[P: "Lcl Scaling", "Lcl Scaling", "", "A",1,1,1]]
                       "P: \"Lcl Scaling\", \"Lcl Scaling\", \"\", \"A\",${dimensions}" data "${stationary}")
    endif()
    set(path "${output}/${kind}")
    file(WRITE "${path}.fbx" "${data}")
    message(STATUS "Checking ${kind}")
    execute_process(COMMAND "${importer}" convert-fbx "${path}.fbx" "${path}" --size 64 RESULT_VARIABLE status)
    if(NOT status EQUAL 0)
        list(APPEND failures "${kind} conversion")
        continue()
    endif()
    # Keep exactly representable linear keys in their ordinary sampler.
    # For the two narrow ramps, the first channel instead carries its
    # original clock and declares two boundary times for glTF validation.
    if(kind MATCHES "^(Direct|CloseKeys|MorphGrid|MorphClock)$")
        file(READ "${path}/Source.gltf" gltf)
        string(JSON sampler GET "${gltf}" animations 0 channels 0 sampler)
        string(JSON input GET "${gltf}" animations 0 samplers ${sampler} input)
        string(JSON count GET "${gltf}" accessors ${input} count)
        if((kind STREQUAL "Direct" AND NOT count EQUAL 4) OR
           (kind STREQUAL "MorphGrid" AND NOT count EQUAL 5) OR
           (kind MATCHES "^(CloseKeys|MorphClock)$" AND NOT count EQUAL 2))
            list(APPEND failures "${kind} clock")
            continue()
        endif()
    endif()
    set(referenceOptions)
    if(kind MATCHES "^SkinnedGroups.*Cross$")
        list(APPEND referenceOptions --separate-skin)
    endif()
    if(NOT kind MATCHES "^Static")
        execute_process(COMMAND "${importer}" character "${path}/Source.gltf" "${path}-Cooked"
                        --size 64 --density 0 RESULT_VARIABLE status)
        if(NOT status EQUAL 0)
            list(APPEND failures "${kind} cook")
            continue()
        endif()
        execute_process(COMMAND "${reference}" "${path}.fbx" "${path}-Cooked" ${referenceOptions} RESULT_VARIABLE status)
        if(NOT status EQUAL 0)
            list(APPEND failures "${kind} playback")
            continue()
        endif()
    endif()
    execute_process(COMMAND "${importer}" create "${path}/Source.gltf" "${path}-Project"
                    --size 64 --density 0 RESULT_VARIABLE status)
    if(NOT status EQUAL 0)
        list(APPEND failures "${kind} project import")
        continue()
    endif()
    execute_process(COMMAND "${reference}" "${path}.fbx" "${path}-Project" ${referenceOptions} RESULT_VARIABLE status)
    if(NOT status EQUAL 0)
        list(APPEND failures "${kind} project playback")
    endif()
endforeach()

# An actual extra model connection must never be treated as the mesh
# frame. Catch both object links and named property links, even when the
# export omitted the associate bind matrix.
file(READ "${output}/SkinnedGroupsAddProduct.fbx" plain)
foreach(relation IN ITEMS Object Property Reverse)
    if(relation STREQUAL "Object")
        set(associate [[C: "OO",701,7]])
    elseif(relation STREQUAL "Property")
        set(associate [[C: "OP",701,7,"AssociateModel"]])
    else()
        set(associate [[C: "PO",7,"AssociateModel",701]])
    endif()
    string(REPLACE [[C: "OO",2,7]] "C: \"OO\",2,7\n    ${associate}" linked "${plain}")
    set(path "${output}/Additive${relation}Link")
    file(WRITE "${path}.fbx" "${linked}")
    execute_process(COMMAND "${importer}" convert-fbx "${path}.fbx" "${path}" --size 64
                    RESULT_VARIABLE status ERROR_VARIABLE message)
    if(status EQUAL 0 OR NOT message MATCHES "associate models require a separate reference")
        list(APPEND failures "Additive ${relation} link diagnostic")
    endif()
endforeach()
file(READ "${output}/SkinnedGroupsAddProductLinked.fbx" linked)
foreach(problem IN ITEMS Ambiguous NonAffine Conflicting)
    if(problem STREQUAL "Ambiguous")
        string(REPLACE [[C: "OO",720,7]] [[C: "OO",720,7
    C: "OO",702,7]] malformed "${linked}")
        set(expected "Ambiguous FBX cluster associate model")
    elseif(problem STREQUAL "Conflicting")
        string(REPLACE [[TransformAssociateModel: *16]] [[AssociateModel: "Model::Relative" {
            Transform: *16 { a: 1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1 }
        }
        TransformAssociateModel: *16]] malformed "${linked}")
        set(expected "Conflicting FBX associate bind matrices")
    else()
        string(REPLACE [[TransformAssociateModel: *16 { a: 0,1,0,0,]]
                       [[TransformAssociateModel: *16 { a: 0,1,0,1,]] malformed "${linked}")
        set(expected "Invalid FBX associate bind matrix")
    endif()
    set(path "${output}/Additive${problem}")
    file(WRITE "${path}.fbx" "${malformed}")
    execute_process(COMMAND "${importer}" convert-fbx "${path}.fbx" "${path}" --size 64
                    RESULT_VARIABLE status ERROR_VARIABLE message)
    if(status EQUAL 0 OR NOT message MATCHES "${expected}")
        list(APPEND failures "Additive ${problem} diagnostic")
    endif()
endforeach()
if(failures)
    list(JOIN failures ", " details)
    message(FATAL_ERROR "Singular transform cases still failing in ${output} include ${details}")
endif()
