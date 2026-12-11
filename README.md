# UEPlugin_ISReverb

This Unreal Plugin aims at creating a framework for artificial reverberation using the Image-Source Method.

## Description

Given the surfaces of a room and the positons of source and listener, sound reflections are represented by Image-Sources (ISs).
ISs are clones of the original source that simulate the original sound being heard by the listener from different directions because of reverberation. Specifically, they are used to compute the paths followed by sound rays inside the room. Sound rays, in turn, serve to approximate with acceptable accuracy the behaviour of sound waves.

The focus of this project is the generation of ISs and the validation of reflection paths for their sound rays, with special attention to implementing different opmizations to drastically cut time costs and achieve real-time computation. The simulation also allows the user the possibility of dinamically disabling different optimizations independently, as well as multithreading, for benchmarking.
The project acts as a framework for the development of a complete artificial reverberator, implementing a system for the real-time auralization of the first few hundred reflection paths by encoding sound signals in Ambisonics format or by panning them withr espect to the listener.
Finally, this project offers a unique view of the scene that highlights the reflective properties of the surfaces used by the simulation, as well as an accurate visualization of the computed reflection paths and their frequency composition and intensity as they travel in the reverberant environment.

For the full process and algorithms implemented in this simulation, refer to the [official documentation](/ISReverbDocumentation.pdf) inside this folder.
This plugin is a full porting of a [previous Unity project](https://github.com/BoardCogs/ISReverb), adding multithreading, visualization, auralization and original optimizations.

## Getting Started

### Dependencies

Running the project to test the plugin requires installing the Epic Games Launcher and Unreal Engine 5.6.

### Executing program

Download this folder and in the Epic Games Launcher navigate to Unreal Engine > Library, then add it as a project from disk if it is not automatically recognised.
If not already installed, the launcher should automatically download the correct editor.

Upon opening the Unreal project, you will find the default level already loaded, complete with a shoebox room to showcase the plugin.

After running the level, in the *Outliner* panel, inside the *ISTest* folder, select the *TestSource* actor.
The *Details* panel will show you all actor properties: among the ones derived from the *IS_Source* class, different fields allow to personalize and launch Image Sources generation, as well as debug and view all sound rays and Image Sources. Just hover on a field to see its tooltip.

In the level, while playing, press F8 to unlock the camera from the character. While holding the right mouse button, use the WASD buttons to freely move the camera and move your mouse to look around.

### Experimenting with the layout

Feel free to change the positions of the *TestSource* and *TestListener* actors, while keeping them inside the *TestRoom*'s collision box, then launch IS generation to try different configurations; or change the position and orientation of the room's surfaces (surfaces already are and always should be children of the *TestRoom* actor, more can be added if needed) to create more complex rooms.
Be careful to extend the room's collision box (a component of the *TestRoom* actor) so that it always covers the entire volume of the room.

### Comparing results

Refer to the *Output Log* panel to see a full review of the final results of each of the two phases of the algorithm and for benchmarking.
To the bottom of the log, a full report is written every time the algorithm finishes, containing the number of generated ISs, the ISs cut by optimizations, the number of valid sound rays detected and, last but not least, the execution time required by the two phases of the algorithm.

## User manual

A complete user manual is provided in the [official documentation](/ISReverbDocumentation.pdf), in Appendix B. It should be consulted to better understand how to model a scene and test the plugin in any kind of environment.

## Authors

[Gianmaria Forte](www.linkedin.com/in/gianmaria-forte-278306261)
