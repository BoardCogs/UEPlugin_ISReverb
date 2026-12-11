#include "IS_Source.h"



// Sets default values
AIS_Source::AIS_Source()
{
	// Set this actor to call Tick() every frame. You can turn this off to improve performance if you don't need it.
	PrimaryActorTick.bCanEverTick = true;
}



void AIS_Source::BeginPlay()
{
	Super::BeginPlay();
}



void AIS_Source::Tick(float DeltaSeconds)
{
	// Recomputing

	if (startupTimer < 0.5)
	{
		startupTimer += DeltaSeconds;
		return;
	}

	// If source has moved
	if ( (FVector3f(this->GetTransform().GetLocation()) - LastSourcePos).Length() > RecomputeDistance || CueISGeneration )
	{
		if (!currentlyExecuting)
		{
			CueISGeneration = false;
			CueRPGeneration = false;
			
			GenerateISs();
		}
		else
		{
			CueISGeneration = true;
		}
	}
	else
	{
		if (GetListener() != nullptr)
		{
			FVector3f listenerPos = FVector3f(GetListener()->GetTransform().GetLocation());

			// If listener has moved
			if ( (listenerPos - LastListenerPos).Length() > RecomputeDistance || CueRPGeneration )
			{
				if (!currentlyExecuting)
				{
					CueRPGeneration = false;
				
					GenerateRP(listenerPos);
				}
				else
				{
					CueRPGeneration = true;
				}
			}
		}
	}
}



void AIS_Source::GenerateISs()
{
	// Getting source position
	FVector3f position = FVector3f( GetTransform().GetLocation() );;

	// Getting listener rooms and position
	AIS_Listener* listener = GetListener();
	TArray<AIS_Room*> listenerRooms;
	FVector3f listenerPos;

	if (listener != nullptr)
	{
		listenerRooms = listener->GetRooms();
		listenerPos = FVector3f(listener->GetTransform().GetLocation());
	}
	else
	{
		return;
	}

	// If listener and source are not in the same room, IS generation is not executed
	if ( !RoomsInCommon(listenerRooms, _rooms) )
	{
		return;
	}

	LastSourcePos = position;

	// Generate tree
	if (EnableMultithreading)
	{
		GenerateISsMT(listenerPos, listenerRooms, position);
	}
	else
	{
		GenerateISsLinear(listenerPos, listenerRooms, position);
	}
}



void AIS_Source::GenerateISsLinear(FVector3f listenerPos, TArray<AIS_Room*> listenerRooms, FVector3f position)
{
	// Set state to currently executing
	currentlyExecuting = true;

	// Call async task that will then execute the ISTree assignment
	CreateISTreeTask(listenerRooms, position, false)
		.Next([this, listenerPos](const IS_Tree& tree)
		{
			AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask, [this, listenerPos, tree]()
			{
				//treesLock.Lock();
				ISTree = tree;
				//treesLock.Unlock();
				
				//GEngine->AddOnScreenDebugMessage(-1, 5.f, FColor::Red, TEXT("Finished async IS generation"));

				GenerateRP(listenerPos);
			});
		});

	/*
	// Generates ISTree and adds it to the array
	IS_Tree tree = IS_Tree(order, position, listenerRooms, WrongSideOfReflector, BackSideSurfaces, BeamTracing, BeamClipping, CutArea);

	//treesLock.Lock();
	ISTree = tree;
	//treesLock.Unlock();

	GenerateRP(listenerPos);
	*/
}



void AIS_Source::GenerateISsMT(FVector3f listenerPos, TArray<AIS_Room*> listenerRooms, FVector3f position)
{
	//GEngine->AddOnScreenDebugMessage(-1, 5.f, FColor::Red, TEXT("Beginning async IS generation"));

	// Set state to currently executing
	currentlyExecuting = true;

	// Call async task that will then execute the ISTree assignment
	CreateISTreeTask(listenerRooms, position, true)
		.Next([this, listenerPos](const IS_Tree& tree)
		{
			AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask, [this, listenerPos, tree]()
			{
				//treesLock.Lock();
				ISTree = tree;
				//treesLock.Unlock();
				
				//GEngine->AddOnScreenDebugMessage(-1, 5.f, FColor::Red, TEXT("Finished async IS generation"));

				GenerateRP(listenerPos);
			});
		});
}



TFuture<IS_Tree> AIS_Source::CreateISTreeTask(TArray<AIS_Room*> listenerRooms, FVector3f position, bool parallelExecution)
{
	TSharedRef<TPromise<IS_Tree>> Promise = MakeShared<TPromise<IS_Tree>>();
	TFuture<IS_Tree> Future = Promise->GetFuture();

	AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask, [this, listenerRooms, position, parallelExecution, Promise]() mutable
	{
		IS_Tree tree = IS_Tree(Order, position, listenerRooms, parallelExecution, WrongSideOfReflector, PreGenerationBacksideCulling, MidGenerationBacksideCulling, BeamTracing, BeamClipping, AreaCulling);
		Promise->SetValue(tree);
	});

	return Future;
}



void AIS_Source::GenerateRP(FVector3f listenerPos)
{
	LastListenerPos = listenerPos;
	
	if (EnableMultithreading)
	{
		GenerateRPMT(listenerPos);
	}
	else
	{
		GenerateRPLinear(listenerPos);
	}
}



void AIS_Source::GenerateRPLinear(FVector3f listenerPos)
{
	// Set state to currently executing
	currentlyExecuting = true;

	IS_SoundRayArray* SoundRaysBackBuffer = GetBackSoundRayBuffer();
	SoundRaysBackBuffer->Empty();

	AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask, [this, listenerPos, SoundRaysBackBuffer]()
	{
		FDateTime StartTime = FDateTime::UtcNow();

		//treesLock.Lock();
		TArray<IS*> nodes = ISTree.Nodes();
		//treesLock.Unlock();
		
		IS_SoundRay soundRay = IS_SoundRay();

		int validPaths = 0;

		for (IS* node : nodes)
		{
			FHitResult hit;
			FCollisionQueryParams traceParams;
			
			TArray<FVector3f> intersections;
			TArray<FVector3f> absorptions1;
			TArray<FVector3f> absorptions2;

			int currentIndex;
			IS* currentNode = nullptr;
			FVector3f from;
			FVector3f to;
			
			// Innocent until proven guilty
			node->HasPath = true;

			intersections.Empty();
			absorptions1.Empty();
			absorptions2.Empty();

			intersections.Add(listenerPos);
			absorptions1.Add(FVector3f::Zero());
			absorptions2.Add(FVector3f::Zero());

			currentIndex = node->Index;
			from = listenerPos;

			// Iterating all checks going up the IS tree
			while (currentIndex != -1)
			{
				currentNode = nodes[currentIndex];
				to = currentNode->Position;

				//GEngine->AddOnScreenDebugMessage(-1, 5.f, FColor::Red, TEXT("Doing the line trace thing"));

				if ( GetWorld()->LineTraceSingleByChannel(hit, FVector(from + (to - from).GetSafeNormal() * 0.01f), FVector(to), TraceChannel, traceParams) )
				{
					AIS_ReflectorSurface* hitSurface = Cast<AIS_ReflectorSurface>( hit.GetActor() );

					//GEngine->AddOnScreenDebugMessage(-1, 5.f, FColor::Red, TEXT("Line trace thing hit something"));

					if ( hitSurface != nullptr && hitSurface == currentNode->Surface )
					{
						intersections.Add( FVector3f( hit.ImpactPoint ) );
						absorptions1.Add( FVector3f( hitSurface->Absorption125 , hitSurface->Absorption250 , hitSurface->Absorption500 ));
						absorptions2.Add( FVector3f( hitSurface->Absorption1000 , hitSurface->Absorption2000 , hitSurface->Absorption4000 ));
						from = FVector3f( hit.ImpactPoint );
					}
					else
					{
						//GEngine->AddOnScreenDebugMessage(-1, 5.f, FColor::Red, TEXT("But the wrong thing"));
						intersections.Add( FVector3f( hit.ImpactPoint ) );
						node->HasPath = false;
						break;
					}
				}
				else
				{
					intersections.Add(to);
					node->HasPath = false;
					break;
				}

				currentIndex = currentNode->Parent;
			}

			// Final check from last intersection to source
			if (node->HasPath)
			{
				to = FVector3f( GetTransform().TransformPosition(FVector3d(0,0,0)) );
				
				if ( !GetWorld()->LineTraceSingleByChannel(hit, FVector(from + (to - from).GetSafeNormal() * 0.01f), FVector(to), TraceChannel, traceParams) )
				{
					intersections.Add( FVector3f( GetTransform().TransformPosition(FVector3d(0,0,0)) ) );
					absorptions1.Add(FVector3f::Zero());
					absorptions2.Add(FVector3f::Zero());
					node->HasPath = true;
					validPaths++;
				}
				else
				{
					intersections.Add( FVector3f( hit.ImpactPoint ) );
					node->HasPath = false;
				}
			}

			// Adding sound ray if valid
			if (node->HasPath)
			{
				soundRay.Clear();

				// Adding first point (source) and setting the position from which the sound arrives to listener
				soundRay.AddRayPoint( IS_SoundRayPoint( intersections[intersections.Num() - 1],
														-1, 1,
														-1, 1,
														-1, 1,
														-1, 1,
														-1, 1,
														-1, 1
														  ) );
				soundRay.ISPosition = node->Position;

				// Sound amplitude is reduced by 6 dB each time distance doubles
				// In this case, the starting amplitude is assumed to be at 1 meter (100 units)
				float cumulativeDistance = 0.0f;
				// Distance covered by the current segment point
				float distance = 0.0f;
				// Total drop in amplitude due to cumulative distance from source
				float totalDrop;
				// Drop in amplitude in last ray point
				float lastAmplitudeDrop = 0.0f;
				// Drop in amplitude in this segment of the ray (total - last)
				float drop;
				// Amplitudes arriving at the ray point 
				float inAmp125;
				float inAmp250;
				float inAmp500;
				float inAmp1000;
				float inAmp2000;
				float inAmp4000;

				for (int i = intersections.Num() - 1; i > 1; i--)
				{
					// Getting the distance covered by this segment
					distance = (intersections[i] - intersections[i-1]).Length();
					// Adding the cumulative distance from source
					cumulativeDistance += distance;
					
					// Total drop in dB is log2( totalDistance / initialDistance )
					// Where initialDistance is the distance of the original level (again, assumed to be 1 meter, 100 units)
					totalDrop = FMath::Log2( FMath::Max(cumulativeDistance, 100) / 100) * 6;
					
					// This is the factor by how much the level drops in this segment of the ray due to spherical distance attenuation
					drop = FMath::Pow( 10, (lastAmplitudeDrop - totalDrop) / 20 );

					// Saved for the next segment
					lastAmplitudeDrop = totalDrop;

					// Computing air absorption for each frequency band
					// ISO 9613, 20° temperature, 40% humidity dB/Km
					// -0.998  -2.83  -5.45  -7.21  -8.24  -10.2

					float airAbs125 = FMath::Pow( 10, (-0.998 * distance / 100000) / 20 );
					float airAbs250 = FMath::Pow( 10, (-2.83 * distance / 100000) / 20 );
					float airAbs500 = FMath::Pow( 10, (-5.45 * distance / 100000) / 20 );
					float airAbs1000 = FMath::Pow( 10, (-7.21 * distance / 100000) / 20 );
					float airAbs2000 = FMath::Pow( 10, (-8.24 * distance / 100000) / 20 );
					float airAbs4000 = FMath::Pow( 10, (-10.2 * distance / 100000) / 20 );
					
					// Incoming level is the outgoing amplitude of the last point minus the drop due to distance and absorption
					inAmp125 = soundRay.GetRayPoint(intersections.Num() - 1 - i)->OutLevel125 * drop * airAbs125;
					inAmp250 = soundRay.GetRayPoint(intersections.Num() - 1 - i)->OutLevel250 * drop * airAbs250;
					inAmp500 = soundRay.GetRayPoint(intersections.Num() - 1 - i)->OutLevel500 * drop * airAbs500;
					inAmp1000 = soundRay.GetRayPoint(intersections.Num() - 1 - i)->OutLevel1000 * drop * airAbs1000;
					inAmp2000 = soundRay.GetRayPoint(intersections.Num() - 1 - i)->OutLevel2000 * drop * airAbs2000;
					inAmp4000 = soundRay.GetRayPoint(intersections.Num() - 1 - i)->OutLevel4000 * drop * airAbs4000;

					// Applying absorption to sound energy
					float outAmp125 = inAmp125 * FMath::Sqrt(1.0 - absorptions1[i-1].X);
					float outAmp250 = inAmp250 * FMath::Sqrt(1.0 - absorptions1[i-1].Y);
					float outAmp500 = inAmp500 * FMath::Sqrt(1.0 - absorptions1[i-1].Z);
					float outAmp1000 = inAmp1000 * FMath::Sqrt(1.0 - absorptions2[i-1].X);
					float outAmp2000 = inAmp2000 * FMath::Sqrt(1.0 - absorptions2[i-1].Y);
					float outAmp4000 = inAmp4000 * FMath::Sqrt(1.0 - absorptions2[i-1].Z);

					// Adding the ray point
					soundRay.AddRayPoint( IS_SoundRayPoint(intersections[i - 1],
														   inAmp125,outAmp125,
														   inAmp250,outAmp250,
														   inAmp500,outAmp500,
														   inAmp1000,outAmp1000,
														   inAmp2000,outAmp2000,
														   inAmp4000,outAmp4000)
														   );
				}

				// All operations regarding level drop due to distance are repeated for the last point
				distance = (intersections[0] - intersections[1]).Length();
				cumulativeDistance += distance;
				totalDrop = FMath::Log2( FMath::Max(cumulativeDistance, 100) / 100) * 6;
				drop = FMath::Pow( 10, (lastAmplitudeDrop - totalDrop) / 20 );

				float airAbs125 = FMath::Pow( 10, (-0.998 * distance / 100000) / 20 );
				float airAbs250 = FMath::Pow( 10, (-2.83 * distance / 100000) / 20 );
				float airAbs500 = FMath::Pow( 10, (-5.45 * distance / 100000) / 20 );
				float airAbs1000 = FMath::Pow( 10, (-7.21 * distance / 100000) / 20 );
				float airAbs2000 = FMath::Pow( 10, (-8.24 * distance / 100000) / 20 );
				float airAbs4000 = FMath::Pow( 10, (-10.2 * distance / 100000) / 20 );
				
				inAmp125 = soundRay.GetRayPoint(soundRay.GetNumRayPoints() - 1)->OutLevel125 * drop * airAbs125;
				inAmp250 = soundRay.GetRayPoint(soundRay.GetNumRayPoints() - 1)->OutLevel250 * drop * airAbs250;
				inAmp500 = soundRay.GetRayPoint(soundRay.GetNumRayPoints() - 1)->OutLevel500 * drop * airAbs500;
				inAmp1000 = soundRay.GetRayPoint(soundRay.GetNumRayPoints() - 1)->OutLevel1000 * drop * airAbs1000;
				inAmp2000 = soundRay.GetRayPoint(soundRay.GetNumRayPoints() - 1)->OutLevel2000 * drop * airAbs2000;
				inAmp4000 = soundRay.GetRayPoint(soundRay.GetNumRayPoints() - 1)->OutLevel4000 * drop * airAbs4000;

				// the final point and final percentage levels are set
				soundRay.AddRayPoint( IS_SoundRayPoint(intersections[0], inAmp125, -1, inAmp250, -1, inAmp500, -1, inAmp1000, -1, inAmp2000, -1, inAmp4000, -1) );
				soundRay.FinalLevels1 = FVector3f(inAmp125,inAmp250,inAmp500);
				soundRay.FinalLevels2 = FVector3f(inAmp1000,inAmp2000,inAmp4000);

				for (int i = SoundRaysBackBuffer->GetNumRays() - 1; i >= -1; i--)
				{
					if (i == -1)
					{
						SoundRaysBackBuffer->SoundRays.Insert(soundRay, 0);						
					}
					else if ( (listenerPos - SoundRaysBackBuffer->GetRay(i)->ISPosition).Length() < (listenerPos - soundRay.ISPosition).Length() )
					{
						SoundRaysBackBuffer->SoundRays.Insert(soundRay, i + 1);
						break;
					}
				}
			}
			
			node->Path = TArray(intersections);
		}

		int totalISs = nodes.Num();

		AsyncTask(ENamedThreads::GameThread, [this, StartTime, validPaths, totalISs]()
		{
			int TimeElapsedInMs = (FDateTime::UtcNow() - StartTime).GetTotalMilliseconds();

			//GEngine->AddOnScreenDebugMessage(-1, 5.f, FColor::Red, TEXT("Finished async reflection paths generation"));
			
			UE_LOG(LogTemp, Display, TEXT("Reflection paths generated in %i milliseconds\n"
										  "%i ISs with a valid path out of %i total ISs\n"),
										  TimeElapsedInMs, validPaths, totalISs);

			currentFrontBufferIs1 = !currentFrontBufferIs1;
			
			DrawDebug();

			// Set state to not currently executing
			currentlyExecuting = false;
		});
	});
}



void AIS_Source::GenerateRPMT(FVector3f listenerPos)
{
	// Set state to currently executing
	currentlyExecuting = true;
	
	IS_SoundRayArray* SoundRaysBackBuffer = GetBackSoundRayBuffer();
	SoundRaysBackBuffer->Empty();
	
	AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask, [this, listenerPos, SoundRaysBackBuffer]()
	{
		//GEngine->AddOnScreenDebugMessage(-1, 5.f, FColor::Red, TEXT("Beginning async reflection paths generation"));
		
		FDateTime StartTime = FDateTime::UtcNow();

		//treesLock.Lock();
		TArray<IS*> nodes = ISTree.Nodes();
		//treesLock.Unlock();

		int validISs = 0;

		FCriticalSection validISsLock;
		FCriticalSection SoundRaysLock;
		FCriticalSection PathLock;
		
		ParallelFor(nodes.Num(), [&](int32 index) mutable
		{
			IS* node = nodes[index];

			FHitResult hit;
			FCollisionQueryParams traceParams;
			
			TArray<FVector3f> intersections;
			TArray<FVector3f> absorptions1;
			TArray<FVector3f> absorptions2;

			int currentIndex;
			IS* currentNode = nullptr;
			FVector3f from;
			FVector3f to;
			
			// Innocent until proven guilty
			node->HasPath = true;

			intersections.Empty();
			absorptions1.Empty();
			absorptions2.Empty();

			intersections.Add(listenerPos);
			absorptions1.Add(FVector3f::Zero());
			absorptions2.Add(FVector3f::Zero());

			currentIndex = node->Index;
			from = listenerPos;

			//AIS_ReflectorSurface* prevSurface = nullptr;

			// Iterating all checks going up the IS tree
			while (currentIndex != -1)
			{
				/*
				if (currentNode != nullptr)
					prevSurface = currentNode->Surface;
				*/
				
				currentNode = nodes[currentIndex];
				to = currentNode->Position;

				/*
				if (prevSurface != nullptr && prevSurface->Normal().Dot(to - from) < 0)
				{
					node->HasPath = false;
					break;
				}
				*/

				//GEngine->AddOnScreenDebugMessage(-1, 5.f, FColor::Red, TEXT("Doing the line trace thing"));

				if ( GetWorld()->LineTraceSingleByChannel(hit, FVector(from + (to - from).GetSafeNormal() * 0.01f), FVector(to), TraceChannel, traceParams) )
				{
					AIS_ReflectorSurface* hitSurface = Cast<AIS_ReflectorSurface>( hit.GetActor() );

					//GEngine->AddOnScreenDebugMessage(-1, 5.f, FColor::Red, TEXT("Line trace thing hit something"));

					if ( hitSurface != nullptr && hitSurface == currentNode->Surface )
					{
						intersections.Add( FVector3f( hit.ImpactPoint ) );
						absorptions1.Add( FVector3f( hitSurface->Absorption125 , hitSurface->Absorption250 , hitSurface->Absorption500 ));
						absorptions2.Add( FVector3f( hitSurface->Absorption1000 , hitSurface->Absorption2000 , hitSurface->Absorption4000 ));
						from = FVector3f( hit.ImpactPoint );
					}
					else
					{
						//GEngine->AddOnScreenDebugMessage(-1, 5.f, FColor::Red, TEXT("But the wrong thing"));
						intersections.Add( FVector3f( hit.ImpactPoint ) );
						node->HasPath = false;
						break;
					}
				}
				else
				{
					intersections.Add(to);
					node->HasPath = false;
					break;
				}

				currentIndex = currentNode->Parent;
			}

			// Final check from last intersection to source
			if (node->HasPath)
			{
				to = FVector3f( GetTransform().TransformPosition(FVector3d(0,0,0)) );

				/*
				if (currentNode != nullptr)
					prevSurface = currentNode->Surface;
				
				if (prevSurface != nullptr && prevSurface->Normal().Dot(to - from) < 0)
				{
					node->HasPath = false;
				}
				*/
				
				if ( !GetWorld()->LineTraceSingleByChannel(hit, FVector(from + (to - from).GetSafeNormal() * 0.01f), FVector(to), TraceChannel, traceParams) )
				{
					intersections.Add( FVector3f( GetTransform().TransformPosition(FVector3d(0,0,0)) ) );
					absorptions1.Add(FVector3f::Zero());
					absorptions2.Add(FVector3f::Zero());
					node->HasPath = true;

					validISsLock.Lock();
					validISs++;
					validISsLock.Unlock();
				}
				else
				{
					intersections.Add( FVector3f( hit.ImpactPoint ) );
					node->HasPath = false;
				}
			}

			// Adding sound ray if valid
			if (node->HasPath)
			{
				IS_SoundRay soundRay = IS_SoundRay();

				// Adding first point (source) and setting the position from which the sound arrives to listener
				soundRay.AddRayPoint( IS_SoundRayPoint( intersections[intersections.Num() - 1],
														-1, 1,
														-1, 1,
														-1, 1,
														-1, 1,
														-1, 1,
														-1, 1
											          ) );
				soundRay.ISPosition = node->Position;

				// Sound amplitude is reduced by 6 dB each time distance doubles
				// In this case, the starting amplitude is assumed to be at 1 meter (100 units)
				float cumulativeDistance = 0.0f;
				// Distance covered by the current segment point
				float distance = 0.0f;
				// Total drop in amplitude due to cumulative distance from source
				float totalDrop;
				// Drop in amplitude in last ray point
				float lastAmplitudeDrop = 0.0f;
				// Drop in amplitude in this segment of the ray (total - last)
				float drop;
				// Amplitudes arriving at the ray point 
				float inAmp125;
				float inAmp250;
				float inAmp500;
				float inAmp1000;
				float inAmp2000;
				float inAmp4000;

				for (int i = intersections.Num() - 1; i > 1; i--)
				{
					// Getting the distance covered by this segment
					distance = (intersections[i] - intersections[i-1]).Length();
					// Adding the cumulative distance from source
					cumulativeDistance += distance;
					
					// Total drop in dB is log2( totalDistance / initialDistance )
					// Where initialDistance is the distance of the original level (again, assumed to be 1 meter, 100 units)
					totalDrop = FMath::Log2( FMath::Max(cumulativeDistance, 100) / 100) * 6;
					
					// This is the factor by how much the level drops in this segment of the ray due to spherical distance attenuation
					drop = FMath::Pow( 10, (lastAmplitudeDrop - totalDrop) / 20 );

					// Saved for the next segment
					lastAmplitudeDrop = totalDrop;

					// Computing air absorption for each frequency band
					// ISO 9613, 20° temperature, 40% humidity dB/Km
					// -0.998  -2.83  -5.45  -7.21  -8.24  -10.2

					float airAbs125 = FMath::Pow( 10, (-0.998 * distance / 100000) / 20 );
					float airAbs250 = FMath::Pow( 10, (-2.83 * distance / 100000) / 20 );
					float airAbs500 = FMath::Pow( 10, (-5.45 * distance / 100000) / 20 );
					float airAbs1000 = FMath::Pow( 10, (-7.21 * distance / 100000) / 20 );
					float airAbs2000 = FMath::Pow( 10, (-8.24 * distance / 100000) / 20 );
					float airAbs4000 = FMath::Pow( 10, (-10.2 * distance / 100000) / 20 );
					
					// Incoming level is the outgoing amplitude of the last point minus the drop due to distance
					inAmp125 = soundRay.GetRayPoint(intersections.Num() - 1 - i)->OutLevel125 * drop * airAbs125;
					inAmp250 = soundRay.GetRayPoint(intersections.Num() - 1 - i)->OutLevel250 * drop * airAbs250;
					inAmp500 = soundRay.GetRayPoint(intersections.Num() - 1 - i)->OutLevel500 * drop * airAbs500;
					inAmp1000 = soundRay.GetRayPoint(intersections.Num() - 1 - i)->OutLevel1000 * drop * airAbs1000;
					inAmp2000 = soundRay.GetRayPoint(intersections.Num() - 1 - i)->OutLevel2000 * drop * airAbs2000;
					inAmp4000 = soundRay.GetRayPoint(intersections.Num() - 1 - i)->OutLevel4000 * drop * airAbs4000;

					// Applying absorption to sound energy
					float outAmp125 = inAmp125 * FMath::Sqrt(1.0 - absorptions1[i-1].X);
					float outAmp250 = inAmp250 * FMath::Sqrt(1.0 - absorptions1[i-1].Y);
					float outAmp500 = inAmp500 * FMath::Sqrt(1.0 - absorptions1[i-1].Z);
					float outAmp1000 = inAmp1000 * FMath::Sqrt(1.0 - absorptions2[i-1].X);
					float outAmp2000 = inAmp2000 * FMath::Sqrt(1.0 - absorptions2[i-1].Y);
					float outAmp4000 = inAmp4000 * FMath::Sqrt(1.0 - absorptions2[i-1].Z);

					// Adding the ray point
					soundRay.AddRayPoint( IS_SoundRayPoint(intersections[i - 1],
										  inAmp125,outAmp125,
										  inAmp250,outAmp250,
										  inAmp500,outAmp500,
										  inAmp1000,outAmp1000,
										  inAmp2000,outAmp2000,
										  inAmp4000,outAmp4000)
								);
				}

				// All operations regarding level drop due to distance are repeated for the last point
				distance = (intersections[0] - intersections[1]).Length();
				cumulativeDistance += distance;
				totalDrop = FMath::Log2( FMath::Max(cumulativeDistance, 100) / 100) * 6;
				drop = FMath::Pow( 10, (lastAmplitudeDrop - totalDrop) / 20 );

				float airAbs125 = FMath::Pow( 10, (-0.998 * distance / 100000) / 20 );
				float airAbs250 = FMath::Pow( 10, (-2.83 * distance / 100000) / 20 );
				float airAbs500 = FMath::Pow( 10, (-5.45 * distance / 100000) / 20 );
				float airAbs1000 = FMath::Pow( 10, (-7.21 * distance / 100000) / 20 );
				float airAbs2000 = FMath::Pow( 10, (-8.24 * distance / 100000) / 20 );
				float airAbs4000 = FMath::Pow( 10, (-10.2 * distance / 100000) / 20 );
				
				inAmp125 = soundRay.GetRayPoint(soundRay.GetNumRayPoints() - 1)->OutLevel125 * drop * airAbs125;
				inAmp250 = soundRay.GetRayPoint(soundRay.GetNumRayPoints() - 1)->OutLevel250 * drop * airAbs250;
				inAmp500 = soundRay.GetRayPoint(soundRay.GetNumRayPoints() - 1)->OutLevel500 * drop * airAbs500;
				inAmp1000 = soundRay.GetRayPoint(soundRay.GetNumRayPoints() - 1)->OutLevel1000 * drop * airAbs1000;
				inAmp2000 = soundRay.GetRayPoint(soundRay.GetNumRayPoints() - 1)->OutLevel2000 * drop * airAbs2000;
				inAmp4000 = soundRay.GetRayPoint(soundRay.GetNumRayPoints() - 1)->OutLevel4000 * drop * airAbs4000;

				// the final point and final percentage levels are set
				soundRay.AddRayPoint( IS_SoundRayPoint(intersections[0], inAmp125, -1, inAmp250, -1, inAmp500, -1, inAmp1000, -1, inAmp2000, -1, inAmp4000, -1) );
				soundRay.FinalLevels1 = FVector3f(inAmp125,inAmp250,inAmp500);
				soundRay.FinalLevels2 = FVector3f(inAmp1000,inAmp2000,inAmp4000);

				SoundRaysLock.Lock();
				
				for (int i = SoundRaysBackBuffer->GetNumRays() - 1; i >= -1; i--)
				{
					if (i == -1)
					{
						SoundRaysBackBuffer->SoundRays.Insert(soundRay, 0);						
					}
					else if ( (listenerPos - SoundRaysBackBuffer->GetRay(i)->ISPosition).Length() < (listenerPos - soundRay.ISPosition).Length() )
					{
						SoundRaysBackBuffer->SoundRays.Insert(soundRay, i + 1);
						break;
					}
				}
				
				SoundRaysLock.Unlock();
			}
			
			PathLock.Lock();
			node->Path = TArray(intersections);
			PathLock.Unlock();
		});

		int totalISs = nodes.Num();

		AsyncTask(ENamedThreads::GameThread, [this, StartTime, validISs, totalISs]()
		{
			int TimeElapsedInMs = (FDateTime::UtcNow() - StartTime).GetTotalMilliseconds();

			//GEngine->AddOnScreenDebugMessage(-1, 5.f, FColor::Red, TEXT("Finished async reflection paths generation"));
			
			UE_LOG(LogTemp, Display, TEXT("Reflection paths generated in %i milliseconds\n"
										  "%i ISs with a valid path out of %i total ISs\n"),
										  TimeElapsedInMs, validISs, totalISs);

			currentFrontBufferIs1 = !currentFrontBufferIs1;
			
			DrawDebug();

			// Set state to not currently executing
			currentlyExecuting = false;
		});
	});
}



int AIS_Source::LinePlaneIntersection(FVector3f* intersection, FVector3f linePoint, FVector3f lineVec, FVector3f planeNormal, FVector3f planePoint, double epsilon)
{
	*intersection = FVector3f::Zero();

	// Calculate the distance between the linePoint and the line-plane intersection point
	float dotNumerator = FVector3f::DotProduct(planePoint - linePoint, planeNormal);
	float dotDenominator = FVector3f::DotProduct(lineVec.GetSafeNormal(), planeNormal);

	// Checks that plane and line are not parallel
	if ( FMath::Abs(dotDenominator) > epsilon)
	{
		float length = dotNumerator / dotDenominator;

		*intersection = linePoint + lineVec.GetSafeNormal() * length;

		return length > 0 ? 1 : -1;
	}
	else
	{
		// The line and plane are parallel (no intersection)
		return 0;
	}
}



bool AIS_Source::RoomsInCommon(TArray<AIS_Room*> a, TArray<AIS_Room*> b)
{
	for (AIS_Room* room : a)
	{
		if (b.Contains(room))
			return true;
	}

	return false;
}



void AIS_Source::UpdateCurrentRoom()
{
	Super::UpdateCurrentRoom();

	Room = TEXT("Currently in");

	if (_rooms.Num() > 0)
	{
		Room.Append(TEXT(":"));
		
		for (AIS_Room* room : _rooms)
		{
			Room.Append(TEXT(" "));
			Room.Append(room->Name);
		}

		Room.Append(TEXT("."));
	}
	else
	{
		Room.Append(TEXT(" no room."));
	}
}



void AIS_Source::PlaySound()
{
	if (SoundEmitter != nullptr && ReflectionsEmitter != nullptr && GetListener() != nullptr)
	{
		// Getting the first listener (there should only be one)
    	FVector3f ListenerPosition = FVector3f(GetListener()->GetTransform().GetLocation());

		FHitResult hit;
		FCollisionQueryParams traceParams;

		// Spawning the original sound
		if (DirectSound && !GetWorld()->LineTraceSingleByChannel(hit, GetTransform().GetLocation(), FVector(ListenerPosition), TraceChannel, traceParams))
		{
			UAudioComponent* OriginalAudio = UGameplayStatics::SpawnSoundAttached(SoundEmitter, this->RootComponent, NAME_None, FVector::Zero(), FRotator::ZeroRotator, EAttachLocation::KeepRelativeOffset, true, 1, 1, 0, SoundAttenuation);
		
			if (OriginalAudio)
			{
				// Distance between source and listener
				float distance = (FVector3f(this->GetTransform().GetLocation()) - ListenerPosition).Length();
				// Distance converted to dB loss, roughly -6 dB each time distance doubles
				float drop = FMath::Log2( FMath::Max(distance, 100) / 100) * 6;
				// dB loss converted into percentage
				float linearDrop = FMath::Pow( 10, -drop / 20 );

				OriginalAudio->SetWaveParameter(TEXT("Sound"), SoundWave);
				OriginalAudio->SetFloatParameter(TEXT("Gain"), SoundGain);
				OriginalAudio->SetFloatParameter(TEXT("Delay"), distance / (343 * 100));
				OriginalAudio->SetFloatParameter(TEXT("Reflection125"), linearDrop);
				OriginalAudio->SetFloatParameter(TEXT("Reflection250"), linearDrop);
				OriginalAudio->SetFloatParameter(TEXT("Reflection500"), linearDrop);
				OriginalAudio->SetFloatParameter(TEXT("Reflection1000"), linearDrop);
				OriginalAudio->SetFloatParameter(TEXT("Reflection2000"), linearDrop);
				OriginalAudio->SetFloatParameter(TEXT("Reflection4000"), linearDrop);
			}
		}

		// Getting the front sound ray buffer
		IS_SoundRayArray* SoundRaysFrontBuffer = GetFrontSoundRayBuffer();
		
		// Spawning sound reflections with accurate spatialization
		int i = 0;
		
		for (IS_SoundRay ray : SoundRaysFrontBuffer->SoundRays)
		{
			if (i < AccurateReflectionsMin)
			{
				i++;
				continue;
			}
			
			if (i > AccurateReflectionsMax)
				break;

			/*
			// Checking if the percentage of remaining energy is not below 0.001%, equivalent to -100 dB
			if (ray.FinalLevels1.X < 0.00001 && ray.FinalLevels1.Y < 0.00001 && ray.FinalLevels1.Z < 0.00001 && ray.FinalLevels2.X < 0.00001 && ray.FinalLevels2.Y < 0.00001 && ray.FinalLevels2.Z < 0.00001)
			{
				i++;
				continue;
			}
			*/
			
			UAudioComponent* ReverbAudio = UGameplayStatics::SpawnSoundAtLocation(this, SoundEmitter, FVector(ray.ISPosition), FRotator::ZeroRotator, 1, 1, 0, SoundAttenuation );
		
			if (ReverbAudio)
			{
				ReverbAudio->SetWaveParameter(TEXT("Sound"), SoundWave);
				ReverbAudio->SetFloatParameter(TEXT("Gain"), SoundGain);
				ReverbAudio->SetFloatParameter(TEXT("Delay"), (ray.ISPosition - ListenerPosition).Length() / (343 * 100));
				ReverbAudio->SetFloatParameter(TEXT("Reflection125"), ray.FinalLevels1.X);
				ReverbAudio->SetFloatParameter(TEXT("Reflection250"), ray.FinalLevels1.Y);
				ReverbAudio->SetFloatParameter(TEXT("Reflection500"), ray.FinalLevels1.Z);
				ReverbAudio->SetFloatParameter(TEXT("Reflection1000"), ray.FinalLevels2.X);
				ReverbAudio->SetFloatParameter(TEXT("Reflection2000"), ray.FinalLevels2.Y);
				ReverbAudio->SetFloatParameter(TEXT("Reflection4000"), ray.FinalLevels2.Z);
			}

			i++;
		}

		// Spawning sound reflections with approximate spatialization
		FVector3f listenerRight = FVector3f (GetListener()->GetActorRightVector() );
		listenerRight = FVector3f(listenerRight.X, listenerRight.Y, 0.0).GetSafeNormal();

		TArray<float> delays;
		TArray<float> angles;
		TArray<float> ref125;
		TArray<float> ref250;
		TArray<float> ref500;
		TArray<float> ref1000;
		TArray<float> ref2000;
		TArray<float> ref4000;
		
		while ( i < SoundRaysFrontBuffer->SoundRays.Num() )
		{
			if (i < ApproximateReflectionsMin)
			{
				i++;
				continue;
			}

			if (i > ApproximateReflectionsMax)
				break;

			delays.Empty();
			angles.Empty();
			ref125.Empty();
			ref250.Empty();
			ref500.Empty();
			ref1000.Empty();
			ref2000.Empty();
			ref4000.Empty();

			float lastDelay;
			
			for (int j = 0 ; j < 10 ; j++, i++)
			{
				if (i < SoundRaysFrontBuffer->SoundRays.Num() && i <= ApproximateReflectionsMax)
				{
					// Getting vector from listener to IS
					FVector3f listenerToIS = SoundRaysFrontBuffer->SoundRays[i].ISPosition - ListenerPosition;

					lastDelay = listenerToIS.Length() / (343 * 100);

					// Setting delay based on distance
					delays.Add(lastDelay);

					// Setting azimuth (1 = right, -1 = left, 0 = front/back)
					listenerToIS = FVector3f(listenerToIS.X, listenerToIS.Y, 0.0);
					listenerToIS.Normalize();
					angles.Add(listenerRight.Dot(listenerToIS));
					
					ref125.Add(SoundRaysFrontBuffer->SoundRays[i].FinalLevels1.X);
					ref250.Add(SoundRaysFrontBuffer->SoundRays[i].FinalLevels1.Y);
					ref500.Add(SoundRaysFrontBuffer->SoundRays[i].FinalLevels1.Z);
					ref1000.Add(SoundRaysFrontBuffer->SoundRays[i].FinalLevels2.X);
					ref2000.Add(SoundRaysFrontBuffer->SoundRays[i].FinalLevels2.Y);
					ref4000.Add(SoundRaysFrontBuffer->SoundRays[i].FinalLevels2.Z);
				}
				else
				{
					delays.Add(lastDelay);
					angles.Add(0); 
					ref125.Add(0);
					ref250.Add(0); 
					ref500.Add(0); 
					ref1000.Add(0); 
					ref2000.Add(0); 
					ref4000.Add(0); 
				}
			}

			UAudioComponent* ReverbAudio = UGameplayStatics::SpawnSound2D(this, ReflectionsEmitter);

			if (ReverbAudio)
			{
				ReverbAudio->SetWaveParameter(TEXT("Sound"), SoundWave);
				ReverbAudio->SetFloatParameter(TEXT("Gain"), SoundGain);
				ReverbAudio->SetFloatArrayParameter(TEXT("Delay"), delays);
				ReverbAudio->SetFloatArrayParameter(TEXT("Azimuth"), angles);
				ReverbAudio->SetFloatArrayParameter(TEXT("Reflection125"), ref125);
				ReverbAudio->SetFloatArrayParameter(TEXT("Reflection250"), ref250);
				ReverbAudio->SetFloatArrayParameter(TEXT("Reflection500"), ref500);
				ReverbAudio->SetFloatArrayParameter(TEXT("Reflection1000"), ref1000);
				ReverbAudio->SetFloatArrayParameter(TEXT("Reflection2000"), ref2000);
				ReverbAudio->SetFloatArrayParameter(TEXT("Reflection4000"), ref4000);
			}
		}

		// Printing the computed RIR's length
		if (SoundRaysFrontBuffer->SoundRays.Num() - 1 >= 0)
		{
			FVector3f listenerToIS = SoundRaysFrontBuffer->SoundRays[SoundRaysFrontBuffer->SoundRays.Num() - 1].ISPosition - ListenerPosition;
			UE_LOG(LogTemp, Display, TEXT("RIR length: %f ms"), listenerToIS.Length() / (343 * 100) * 1000 );
		}
		
	}
}



void AIS_Source::DrawDebug()
{
	FlushPersistentDebugLines(GetWorld());


	
	// Draws original source and ISs
	if (DrawSourcesAndListener)
	{
		// Draw original source
		//DrawDebugPoint(GetWorld(), GetTransform().TransformPosition(FVector3d(0,0,0)), 10, FColor::Red, true, -1);
		DrawDebugLine(GetWorld(), GetTransform().TransformPosition(FVector3d(SourceAndListenerSize,0,0)), GetTransform().TransformPosition(FVector3d(-SourceAndListenerSize,0,0)), FColor::Black, true, -1, 0, 4);
		DrawDebugLine(GetWorld(), GetTransform().TransformPosition(FVector3d(0,SourceAndListenerSize,0)), GetTransform().TransformPosition(FVector3d(0,-SourceAndListenerSize,0)), FColor::Black, true, -1, 0, 4);
		DrawDebugLine(GetWorld(), GetTransform().TransformPosition(FVector3d(0,0,SourceAndListenerSize)), GetTransform().TransformPosition(FVector3d(0,0,-SourceAndListenerSize)), FColor::Black, true, -1, 0, 4);

		// Draw listener
		if (GetListener() != nullptr)
			DrawDebugSphere(GetWorld(), GetListener()->GetTransform().TransformPosition(FVector3d(0,0,0)), SourceAndListenerSize, 50, FColor::Black, true, -1, 0, 4);

		// Draw image Sources
		//treesLock.Lock();
		for (IS* node : ISTree.Nodes())
		{
			DrawDebugPoint(GetWorld(), FVector(node->Position), ISSize, FColor::Black, true, -1);
		}
		//treesLock.Unlock();
	}


	
	//Draw all reflections paths in a given order interval
	if (MinOrder != -1 && MaxOrder != -1)
	{
		// Check if the niagara system is valid
		if (SoundRayFX->IsValid())
		{
			// i iterates on the sound rays
			int i = 0;
			// n iterates on the niagara effects
			int n = 0;

			// Getting the front sound ray buffer
			IS_SoundRayArray* SoundRaysFrontBuffer = GetFrontSoundRayBuffer();

			// For all sound rays
			for ( ; i < SoundRaysFrontBuffer->GetNumRays(); i++ )
			{
				// Ray order equals number of points -2 (source and listener are not reflections)
				int rayOrder = SoundRaysFrontBuffer->GetRay(i)->GetNumRayPoints() - 2;

				// Draw the ray if it's in the specified order range
				if (rayOrder >= MinOrder && rayOrder <= MaxOrder)
				{
					UNiagaraComponent* NiagaraComp = nullptr;

					if (NiagaraEffects.Num() > n)
					{
						if (NiagaraEffects[n] != nullptr)
						{
							NiagaraComp = NiagaraEffects[n];
						}
						else
						{
							NiagaraComp = UNiagaraFunctionLibrary::SpawnSystemAtLocation(this, SoundRayFX, GetActorLocation(), FRotator(1), FVector(1), false, true);
							NiagaraEffects.Insert( NiagaraComp , n );
						}
					}
					else
					{
						NiagaraComp = UNiagaraFunctionLibrary::SpawnSystemAtLocation(this, SoundRayFX, GetActorLocation(), FRotator(1), FVector(1), false, true);
						NiagaraEffects.Add( NiagaraComp );	
					}

					TArray<FVector> Ray = TArray<FVector>();
					TArray<float> AmplitudesLow = TArray<float>();
					TArray<float> AmplitudesMed = TArray<float>();
					TArray<float> AmplitudesHigh = TArray<float>();

					IS_SoundRay* ray = SoundRaysFrontBuffer->GetRay(i);
					IS_SoundRayPoint* point;

					for ( int j = 0 ; j < ray->GetNumRayPoints() ; j++ )
					{
						point = ray->GetRayPoint(j);

						// Building Niagara FX input parameters
						// Ray position
						Ray.Add(FVector(point->PointPosition));
						AmplitudesLow.Add(FMath::Max( 0.0, VisualSoundLevel + 20 * FMath::LogX( 10, (point->InLevel125 + point->InLevel250) / 2 ) ) );
						AmplitudesLow.Add(FMath::Max( 0.0, VisualSoundLevel + 20 * FMath::LogX( 10, (point->OutLevel125 + point->OutLevel250) / 2 ) ) );
						AmplitudesMed.Add(FMath::Max( 0.0, VisualSoundLevel + 20 * FMath::LogX( 10, (point->InLevel500 + point->InLevel1000) / 2 ) ) );
						AmplitudesMed.Add(FMath::Max( 0.0, VisualSoundLevel + 20 * FMath::LogX( 10, (point->OutLevel500 + point->OutLevel1000) / 2 ) ) );
						AmplitudesHigh.Add(FMath::Max( 0.0, VisualSoundLevel + 20 * FMath::LogX( 10, (point->InLevel2000 + point->InLevel4000) / 2 ) ) );
						AmplitudesHigh.Add(FMath::Max( 0.0, VisualSoundLevel + 20 * FMath::LogX( 10, (point->OutLevel2000 + point->OutLevel4000) / 2 ) ) );
					}

					//UNiagaraComponent* NiagaraComp = NiagaraActor->GetComponentByClass<UNiagaraComponent>();

					if (NiagaraComp != nullptr)
					{
						UNiagaraDataInterfaceArrayFunctionLibrary::SetNiagaraArrayPosition(NiagaraComp, FName("Ray"), Ray);
						UNiagaraDataInterfaceArrayFunctionLibrary::SetNiagaraArrayFloat(NiagaraComp, FName("AmplitudesLow"), AmplitudesLow);
						UNiagaraDataInterfaceArrayFunctionLibrary::SetNiagaraArrayFloat(NiagaraComp, FName("AmplitudesMed"), AmplitudesMed);
						UNiagaraDataInterfaceArrayFunctionLibrary::SetNiagaraArrayFloat(NiagaraComp, FName("AmplitudesHigh"), AmplitudesHigh);
						NiagaraComp->SetFloatParameter(FName("InitialAmplitude"), VisualSoundLevel);
						NiagaraComp->Activate(true);
					}

					n++;
				}
			}

			for ( ; n < NiagaraEffects.Num(); n++ )
			{
				if (NiagaraEffects[n] != nullptr)
				{
					NiagaraEffects[n]->DestroyInstance();
					NiagaraEffects.RemoveAt(n);
					n--;
				}
				else
				{
					NiagaraEffects.RemoveAt(n);
					n--;
				}
			}
		}
		else
		{
			GEngine->AddOnScreenDebugMessage(-1, 5.f, FColor::Red, TEXT("Warning: the selected Niagara System is not valid, please select IS_SoundRaysFX"));
		}

		/*
		if (trees.Num() > 0)
		{
			// Getting the first listener (tests should only be performed with one)
			TArray<AIS_Listener*> listeners; 
			trees.GetKeys(listeners);
    		
			for (IS* node : trees[listeners[0]].Nodes())
			{
				if (node->Order >= MinOrder && node->Order <= MaxOrder && node->HasPath)
				{
					for (int i = 0; i < node->Path.Num() - 1; i++)
					{
						DrawDebugLine(GetWorld(), FVector(node->Path[i]), FVector(node->Path[i + 1]), FColor::Black, true, -1, 0, 2);
					}
				}

				if (node->Order > MaxOrder)
					break;
			}
		}
		*/
	}
	else
	{
		for ( int n = 0 ; n < NiagaraEffects.Num(); n++ )
		{
			if (NiagaraEffects[n] != nullptr)
			{
				NiagaraEffects[n]->DestroyInstance();
				NiagaraEffects.RemoveAt(n);
				n--;
			}
			else
			{
				NiagaraEffects.RemoveAt(n);
				n--;
			}
		}
	}
	

	
	// Draws reflection path for the node to check
	if (CheckNode != -1 && DrawRay)
	{
		//treesLock.Lock();
		TArray<IS*> nodes = ISTree.Nodes();
		//treesLock.Unlock();
		
		if (CheckNode >= 0 && CheckNode < nodes.Num())
		{
			IS* node = nodes[CheckNode];
			FColor color;

			if (node->HasPath == true)
				color = FColor::Black;
			else
				color = FColor::Red;

			for (int i = 0; i < node->Path.Num() - 1; i++)
			{
				DrawDebugLine(GetWorld(), FVector(node->Path[i]), FVector(node->Path[i + 1]), color, true, -1, 0, LineSize);
			}
		}
	}


	
	// Draws beam tracing and clipping process for the node to check
	if (CheckNode != -1)
	{
		//treesLock.Lock();
		TArray<IS*> nodes = ISTree.Nodes();
		//treesLock.Unlock();
		
		if (CheckNode >= 0 && CheckNode < nodes.Num() && nodes[CheckNode]->Parent != -1)
		{
			IS* node = nodes[CheckNode];
			IS* nodeParent = nodes[node->Parent];

			// Displays the parent node index as a readonly field
			ParentNode = node->Parent;

			// Highlights the selected IS in red
			DrawDebugPoint(GetWorld(), FVector(node->Position), ISSize*2, FColor::Red, true, -1);
			//DrawDebugSphere(GetWorld(), FVector(node->Position), 30, 16, FColor::Red, true, -1, 0, 2);

			// Draws the resulting beam projection on the reflector
			for (IS_ReflectorEdge edge : node->BeamPoints.Edges())
			{
				DrawDebugLine(GetWorld(), FVector(edge.PointA - (edge.PointA - nodeParent->Position).GetSafeNormal() * 2 ), FVector(edge.PointB - (edge.PointB - nodeParent->Position).GetSafeNormal() * 2), FColor::Red, true, -1, 0, LineSize*1.3f);
			}

			// Creates normal of plane on which the reflector lies
			FVector3f planeNormal = FVector3f::CrossProduct(node->BeamPoints.Points()[1] - node->BeamPoints.Points()[0], node->BeamPoints.Points()[2] - node->BeamPoints.Points()[0]);

			// Draws the parent related gizmos
			//Gizmos.color = Color.blue;

			// Highlights the parent IS in blue
			DrawDebugPoint(GetWorld(), FVector(nodeParent->Position), ISSize*2, FColor::Blue, true, -1);
			//DrawDebugSphere(GetWorld(), FVector(nodeParent->Position), 30, 16, FColor::Blue, true, -1, 0, 2);

			// Draws parent beam points
			for (IS_ReflectorEdge edge : nodeParent->BeamPoints.Edges())
			{
				DrawDebugLine(GetWorld(), FVector(edge.PointA), FVector(edge.PointB), FColor::Blue, true, -1, 0, LineSize);
			}

			TArray<FVector3f> intersections;
			bool allIntersectionsFound = true;
			FVector3f intersection;

			// Saves projection intersections on reflector plane
			for (FVector3f point : nodeParent->BeamPoints.Points())
			{
				int result = LinePlaneIntersection(&intersection, nodeParent->Position, point - nodeParent->Position, planeNormal, node->BeamPoints.Points()[0]);

				if (result == -1)
				{
					allIntersectionsFound = false;
					break;
				}
				else
				{
					intersections.Add(intersection);
				}
			}

			// Draws projection beam
			for (int i = 0; i < nodeParent->BeamPoints.Points().Num(); i++)
			{
				if (allIntersectionsFound && i < intersections.Num())
				{
					DrawDebugLine(GetWorld(), FVector(nodeParent->Position), FVector(intersections[i]), FColor::Blue, true, -1, 0, LineSize);	
				}
				else
				{
					DrawDebugLine(GetWorld(), FVector(nodeParent->Position), FVector(nodeParent->BeamPoints.Points()[i] + (nodeParent->BeamPoints.Points()[i] - nodeParent->Position).GetSafeNormal() * 5000), FColor::Blue, true, -1, 0, LineSize);
				}
			}

			// Draws projection of beam points and beam edges upon the reflector plane
			if (DrawPlaneProjection && allIntersectionsFound)
			{
				for (IS_ReflectorEdge edge : nodeParent->BeamPoints.Edges())
				{
					int indexA = nodeParent->BeamPoints.Points().IndexOfByKey(edge.PointA);
					int indexB = nodeParent->BeamPoints.Points().IndexOfByKey(edge.PointB);
					
					DrawDebugLine(GetWorld(), FVector(intersections[indexA]), FVector(intersections[indexB]), FColor::Blue, true, -1, 0, LineSize);
				}
			}
		}
	}
}



IS_SoundRayArray* AIS_Source::GetFrontSoundRayBuffer()
{
	if (currentFrontBufferIs1)
		return &SoundRaysBuffer1;
	else
		return &SoundRaysBuffer2;
}



IS_SoundRayArray* AIS_Source::GetBackSoundRayBuffer()
{
	if (currentFrontBufferIs1)
		return &SoundRaysBuffer2;
	else
		return &SoundRaysBuffer1;
}



AIS_Listener* AIS_Source::GetListener()
{
	// Getting all listeners
	TArray<AActor*> listeners; 
	UGameplayStatics::GetAllActorsOfClass(GetWorld(), AIS_Listener::StaticClass(), listeners);
	
	if (listeners.Num() > 0)
		return Cast<AIS_Listener>(listeners[0]);
	else
		return nullptr;
}